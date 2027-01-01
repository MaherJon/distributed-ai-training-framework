#include "worker.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "logger.hpp"
#include "mahe/kernel.hpp"
#include "model.hpp"
#include "rng.hpp"
#include "util.hpp"
#include "wire.hpp"

namespace mahe {

namespace {
Logger g_log("mahe.worker");
}

double micro_benchmark() {
  const int N = 128;
  Rng rng(12345);
  std::vector<float> a(static_cast<size_t>(N * N));
  std::vector<float> b(static_cast<size_t>(N * N));
  std::vector<float> c(static_cast<size_t>(N * N), 0.0f);
  for (size_t i = 0; i < a.size(); ++i) {
    a[i] = static_cast<float>(rng.normal());
    b[i] = static_cast<float>(rng.normal());
  }
  auto mul = [&]() {
    for (int i = 0; i < N; ++i) {
      for (int k = 0; k < N; ++k) {
        float aik = a[static_cast<size_t>(i * N + k)];
        int boff = k * N;
        int coff = i * N;
        for (int j = 0; j < N; ++j)
          c[static_cast<size_t>(coff + j)] +=
              aik * b[static_cast<size_t>(boff + j)];
      }
    }
  };
  mul();  // warmup
  const int reps = 10;
  auto t0 = std::chrono::high_resolution_clock::now();
  for (int r = 0; r < reps; ++r) mul();
  auto t1 = std::chrono::high_resolution_clock::now();
  double dt = std::chrono::duration<double>(t1 - t0).count();
  if (dt < 1e-6) dt = 1e-6;
  return std::round((static_cast<double>(reps) / dt) * 1000.0) / 1000.0;
}

WorkerNode::WorkerNode(CoreNode& core, int hidden, uint32_t seed)
    : core_(core), hidden_(hidden), seed_(seed) {
  core_.set_message_handler(
      [this](uint32_t, const Message& msg) { on_message(msg); });
}

const Dataset& WorkerNode::dataset_for(const DatasetSpec& spec) {
  std::string sig = spec_dumps(spec);
  if (!has_dataset_ || sig != dataset_sig_) {
    dataset_ = make_dataset(spec);
    dataset_sig_ = sig;
    has_dataset_ = true;
  }
  return dataset_;
}

void WorkerNode::on_message(const Message& msg) {
  if (msg.type == MsgType::TASK_ASSIGN) {
    try {
      handle_task(msg);
    } catch (const std::exception& e) {
      g_log.error(std::string("任务处理失败：") + e.what());
    }
  } else if (msg.type == MsgType::BYE) {
    g_log.info("收到 BYE，退出");
    stop_flag.store(true);
  }
}

WorkerNode::LocalResult WorkerNode::train_local(
    const std::vector<float>& params, const Dataset& shard, int k_steps,
    int batch, double lr, int n_features, int n_classes) {
  LocalResult res;
  MLP model(n_features, hidden_, n_classes, seed_);
  model.load(params);
  const std::vector<float> before = model.params();

  const int n = static_cast<int>(shard.y.size());
  Rng rng(seed_ + 1u);
  double loss = 0.0;
  if (n > 0) {
    std::vector<float> Xb;
    std::vector<int> yb;
    for (int step = 0; step < k_steps; ++step) {
      int m = std::min(batch, n);
      Xb.resize(static_cast<size_t>(m * n_features));
      yb.resize(static_cast<size_t>(m));
      for (int i = 0; i < m; ++i) {
        int idx = rng.next_int(n);
        for (int j = 0; j < n_features; ++j)
          Xb[static_cast<size_t>(i * n_features + j)] =
              shard.X[static_cast<size_t>(idx * n_features + j)];
        yb[static_cast<size_t>(i)] = shard.y[static_cast<size_t>(idx)];
      }
      MLP::GradResult g =
          model.loss_and_grads(Xb.data(), yb.data(), m);
      loss = g.loss;
      kernel::sgd_update_f32(model.params_mut().data(), g.grads.data(),
                             static_cast<float>(lr), g.grads.size());
    }
  }
  const std::vector<float>& after = model.params();
  res.delta.resize(after.size());
  for (size_t i = 0; i < after.size(); ++i)
    res.delta[i] = after[i] - before[i];
  res.loss = loss;
  return res;
}

void WorkerNode::handle_task(const Message& msg) {
  WireUnpacked up = wire_unpack(msg.payload);
  const Json& meta = up.meta;
  const int round_id = static_cast<int>(meta.get("round").as_int(0));
  const int task_id = static_cast<int>(meta.get("task_id").as_int(0));
  const long long offset = meta.get("shard_offset").as_int(0);
  const long long length = meta.get("shard_len").as_int(0);
  const int k_steps = static_cast<int>(meta.get("k_steps").as_int(20));
  const int batch = static_cast<int>(meta.get("batch").as_int(64));
  const double lr = meta.get("lr").as_double(0.5);
  std::vector<float> params = blob_to_vec(up.blob);

  DatasetSpec spec = normalize_spec(meta.get("dataset"));
  const Dataset& ds = dataset_for(spec);
  Dataset shard = shard_dataset(ds, offset, length);

  uint64_t t0 = now_ms();
  LocalResult r = train_local(params, shard, k_steps, batch, lr,
                              spec.n_features, spec.n_classes);
  double dt = static_cast<double>(now_ms() - t0) / 1000.0;
  g_log.info(fmt("round=%d task=%d shard=[%lld,+%lld) loss=%.4f 用时=%.2fs",
                 round_id, task_id, offset, length, r.loss, dt));

  Json reply_meta = Json::object();
  reply_meta.set("task_id", Json::integer(task_id));
  reply_meta.set("round", Json::integer(round_id));
  reply_meta.set("n_samples", Json::integer(length));
  reply_meta.set("loss", Json::number(r.loss));
  reply_meta.set("train_seconds", Json::number(dt));

  Message grad;
  grad.type = MsgType::GRAD_PUSH;
  grad.payload = wire_pack(reply_meta, vec_to_blob(r.delta));
  if (!core_.send_to_master(grad))
    g_log.warn("GRAD_PUSH 发送失败（背压或断线）");

  Json ack_meta = Json::object();
  ack_meta.set("task_id", Json::integer(task_id));
  Message ack;
  ack.type = MsgType::TASK_ACK;
  ack.payload = wire_pack(ack_meta);
  core_.send_to_master(ack);
}

}  // namespace mahe
