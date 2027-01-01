#include "master.hpp"

#include <algorithm>
#include <cmath>

#include "logger.hpp"
#include "mahe/kernel.hpp"
#include "model.hpp"
#include "npz.hpp"
#include "util.hpp"
#include "wire.hpp"

namespace mahe {

namespace {
Logger g_log("mahe.master");

double round4(double x) { return std::round(x * 10000.0) / 10000.0; }
}  // namespace

void ParameterServer::aggregate(const std::vector<DeltaEntry>& deltas) {
  long long total = 0;
  for (const auto& d : deltas) total += d.n;
  if (total == 0) return;
  std::vector<float> acc(params.size(), 0.0f);
  std::vector<float> scaled(params.size(), 0.0f);
  for (const auto& d : deltas) {
    if (d.delta.size() != params.size()) continue;
    float w = static_cast<float>(static_cast<double>(d.n) /
                                 static_cast<double>(total));
    for (size_t i = 0; i < params.size(); ++i) scaled[i] = d.delta[i] * w;
    kernel::reduce_add_f32(acc.data(), scaled.data(), acc.size());
  }
  kernel::reduce_add_f32(params.data(), acc.data(), params.size());
  round += 1;
}

MasterNode::MasterNode(CoreNode& core, int hidden, const DatasetSpec& dataset,
                       EventHandler on_event)
    : core_(core), hidden_(hidden), on_event_(std::move(on_event)),
      dataset_(dataset), ps_(0) {
  build_model();
  core_.set_message_handler(
      [this](uint32_t node_id, const Message& msg) { on_message(node_id, msg); });
  core_.set_on_node_join([this](const NodeInfo& n) {
    MasterEvent ev;
    ev.type = "node_join";
    ev.id = n.id;
    ev.name = n.name;
    ev.cores = n.cores;
    ev.score = n.score;
    emit(ev);
  });
  core_.set_on_node_dead([this](const NodeInfo& n) {
    MasterEvent ev;
    ev.type = "node_dead";
    ev.id = n.id;
    ev.name = n.name;
    emit(ev);
  });
}

MasterNode::~MasterNode() {
  core_.set_message_handler(nullptr);
  core_.set_on_node_join(nullptr);
  core_.set_on_node_dead(nullptr);
}

void MasterNode::build_model() {
  MLP model(dataset_.n_features, hidden_, dataset_.n_classes, 0);
  ps_ = ParameterServer(model.vector_size());
  ps_.params = model.params();
}

bool MasterNode::set_dataset(const DatasetSpec& spec) {
  if (spec.id == dataset_.id && spec_dumps(spec) == spec_dumps(dataset_))
    return false;
  bool dims_changed = spec.n_features != dataset_.n_features ||
                      spec.n_classes != dataset_.n_classes;
  dataset_ = spec;
  if (dims_changed) {
    {
      std::lock_guard<std::mutex> lk(delta_mtx_);
      round_deltas_.clear();
    }
    build_model();
  }
  return true;
}

void MasterNode::emit(const MasterEvent& ev) {
  if (!on_event_) return;
  try {
    on_event_(ev);
  } catch (const std::exception& e) {
    g_log.error(std::string("事件回调异常：") + e.what());
  }
}

void MasterNode::on_message(uint32_t, const Message& msg) {
  if (msg.type != MsgType::GRAD_PUSH) return;
  try {
    WireUnpacked up = wire_unpack(msg.payload);
    DeltaEntry entry;
    entry.n = up.meta.get("n_samples").as_int(0);
    entry.delta = blob_to_vec(up.blob);
    entry.meta = up.meta;
    int round_id = static_cast<int>(up.meta.get("round").as_int(0));
    uint32_t task_id =
        static_cast<uint32_t>(up.meta.get("task_id").as_int(0));
    {
      std::lock_guard<std::mutex> lk(delta_mtx_);
      round_deltas_[round_id].push_back(std::move(entry));
    }
    core_.scheduler().task_done(task_id);
  } catch (const std::exception& e) {
    g_log.error(std::string("解析 GRAD_PUSH 失败：") + e.what());
  }
}

bool MasterNode::kick(uint32_t node_id) {
  Message bye{MsgType::BYE, 0, 0, "reason=kicked\n"};
  core_.send_to(node_id, bye);
  core_.scheduler().remove_node(node_id);
  MasterEvent ev;
  ev.type = "node_removed";
  ev.id = node_id;
  emit(ev);
  return true;
}

std::vector<uint32_t> MasterNode::clear_nodes() {
  std::vector<uint32_t> ids;
  for (const auto& n : core_.scheduler().nodes()) ids.push_back(n.id);
  for (uint32_t id : ids) kick(id);
  return ids;
}

std::vector<NodeInfo> MasterNode::nodes() const {
  return core_.scheduler().nodes();
}

bool MasterNode::wait_workers(int min_workers, double timeout_s) {
  uint64_t t0 = now_ms();
  uint64_t last_note = 0;
  for (;;) {
    double elapsed = static_cast<double>(now_ms() - t0) / 1000.0;
    if (elapsed >= timeout_s) return false;
    long long alive = static_cast<long long>(core_.scheduler().alive_count());
    if (alive >= min_workers) return true;
    if (stop_flag.load()) return false;
    uint64_t now = now_ms();
    if (now - last_note > 15000) {
      last_note = now;
      g_log.info(fmt("等待 Worker 入网（当前 %lld / 需要 %d）…", alive,
                     min_workers));
    }
    sleep_ms(200);
  }
}

const Dataset& MasterNode::eval_dataset() {
  std::lock_guard<std::mutex> lk(eval_mtx_);
  std::string sig = spec_dumps(dataset_);
  if (!has_eval_ || sig != eval_sig_) {
    eval_ds_ = make_dataset(dataset_);
    eval_sig_ = sig;
    has_eval_ = true;
  }
  return eval_ds_;
}

std::optional<MasterNode::RoundStat> MasterNode::train_round(
    int k_steps, int batch, double lr, double quorum_ratio,
    double round_timeout_s) {
  auto all_nodes = core_.scheduler().nodes();
  std::vector<NodeInfo> nodes;
  for (const auto& n : all_nodes)
    if (n.alive) nodes.push_back(n);
  if (nodes.empty()) return std::nullopt;

  const int round_id = ps_.round + 1;
  auto split = core_.scheduler().weighted_split(
      static_cast<uint64_t>(dataset_.size));
  if (split.empty()) return std::nullopt;

  std::string params_blob = vec_to_blob(ps_.params);
  std::map<uint32_t, uint32_t> assigned;  // node_id -> task_id
  {
    std::lock_guard<std::mutex> lk(delta_mtx_);
    round_deltas_[round_id].clear();
  }

  uint64_t offset = 0;
  for (const auto& kv : split) {
    uint32_t nid = kv.first;
    uint64_t size = kv.second;
    uint32_t task_id = core_.scheduler().create_task();
    core_.scheduler().assign_task(task_id, nid);

    Json meta = Json::object();
    meta.set("task_id", Json::integer(task_id));
    meta.set("round", Json::integer(round_id));
    meta.set("shard_offset", Json::integer(static_cast<long long>(offset)));
    meta.set("shard_len", Json::integer(static_cast<long long>(size)));
    meta.set("k_steps", Json::integer(k_steps));
    meta.set("batch", Json::integer(batch));
    meta.set("lr", Json::number(lr));
    meta.set("dataset", spec_to_json(dataset_));

    Message msg;
    msg.type = MsgType::TASK_ASSIGN;
    msg.payload = wire_pack(meta, params_blob);
    bool ok = core_.send_to(nid, msg);
    if (!ok) {
      core_.scheduler().task_failed(task_id);
      g_log.warn(fmt("节点 %u 派发失败，任务回收", nid));
    } else {
      assigned[nid] = task_id;
    }
    offset += size;
  }
  if (assigned.empty()) return std::nullopt;

  const size_t quorum = std::max<size_t>(
      1, static_cast<size_t>(std::ceil(quorum_ratio * assigned.size())));
  const uint64_t deadline = now_ms() + static_cast<uint64_t>(round_timeout_s * 1000.0);
  for (;;) {
    size_t got = 0;
    {
      std::lock_guard<std::mutex> lk(delta_mtx_);
      auto it = round_deltas_.find(round_id);
      if (it != round_deltas_.end()) got = it->second.size();
    }
    if (got >= quorum || got >= assigned.size()) break;
    if (now_ms() >= deadline || stop_flag.load()) {
      g_log.warn(fmt("round=%d 超时：%zu/%zu 节点回报，按 quorum 聚合",
                     round_id, got, assigned.size()));
      break;
    }
    sleep_ms(100);
  }

  std::vector<DeltaEntry> entries;
  {
    std::lock_guard<std::mutex> lk(delta_mtx_);
    auto it = round_deltas_.find(round_id);
    if (it != round_deltas_.end()) {
      entries = std::move(it->second);
      round_deltas_.erase(it);
    }
  }
  if (entries.empty()) {
    g_log.warn(fmt("round=%d 无任何回报，跳过", round_id));
    return std::nullopt;
  }

  ps_.aggregate(entries);

  // 评估（固定留出集：数据集前 1000 条）
  const Dataset& ds = eval_dataset();
  const int d = dataset_.n_features;
  const int take = static_cast<int>(std::min<long long>(1000, ds.count()));
  MLP model(d, hidden_, dataset_.n_classes, 0);
  model.load(ps_.params);
  double acc = 0.0, loss = 0.0;
  if (take > 0) {
    acc = model.accuracy(ds.X.data(), ds.y.data(), take);
    loss = model.loss_and_grads(ds.X.data(), ds.y.data(), take).loss;
  }

  RoundStat stat;
  stat.round = ps_.round;
  stat.workers = static_cast<int>(entries.size());
  stat.eval_loss = round4(loss);
  stat.eval_acc = round4(acc);
  stat.alive = static_cast<long long>(core_.scheduler().alive_count());
  g_log.info(fmt("round=%d workers=%d eval_loss=%.4f eval_acc=%.4f",
                 stat.round, stat.workers, stat.eval_loss, stat.eval_acc));

  MasterEvent ev;
  ev.type = "round";
  ev.round = stat.round;
  ev.workers = stat.workers;
  ev.eval_loss = stat.eval_loss;
  ev.eval_acc = stat.eval_acc;
  ev.alive = stat.alive;
  emit(ev);
  return stat;
}

bool MasterNode::train(const TrainOptions& opts) {
  stop_flag.store(false);
  if (opts.has_dataset && set_dataset(opts.dataset)) {
    g_log.info(fmt("数据集：%s（%d 类 · %lld 样本）", dataset_.name.c_str(),
                   dataset_.n_classes, dataset_.size));
  }
  g_log.info(fmt("等待 worker 入网（≥%d，最多 %.0fs）…", opts.min_workers,
                 opts.wait_timeout_s));
  if (!wait_workers(opts.min_workers, opts.wait_timeout_s)) {
    g_log.error("无 worker 入网，退出本轮训练");
    MasterEvent ev;
    ev.type = "train_end";
    ev.round = ps_.round;
    ev.reason = "no_worker";
    emit(ev);
    return false;
  }
  sleep_ms(1000);  // 等 worker 装好消息处理器，避免首轮任务被丢弃

  {
    MasterEvent ev;
    ev.type = "train_start";
    ev.rounds = opts.rounds;
    ev.dataset = dataset_.name;
    emit(ev);
  }

  for (int i = 0; i < opts.rounds; ++i) {
    if (stop_flag.load()) break;
    auto stat = train_round(opts.k_steps, opts.batch, opts.lr);
    if (!stat) {
      sleep_ms(500);
      continue;
    }
    if (!opts.ckpt_path.empty() && opts.ckpt_every > 0 &&
        stat->round % opts.ckpt_every == 0) {
      save_checkpoint(opts.ckpt_path, ps_.params, ps_.round);
      g_log.info(fmt("检查点已保存：%s (round=%d)", opts.ckpt_path.c_str(),
                     ps_.round));
    }
  }
  if (!opts.ckpt_path.empty()) {
    save_checkpoint(opts.ckpt_path, ps_.params, ps_.round);
    g_log.info(fmt("检查点已保存：%s (round=%d)", opts.ckpt_path.c_str(),
                   ps_.round));
  }
  {
    MasterEvent ev;
    ev.type = "train_end";
    ev.round = ps_.round;
    emit(ev);
  }
  return true;
}

}  // namespace mahe
