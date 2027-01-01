#include "data.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "rng.hpp"

namespace mahe {

namespace {

DatasetSpec make_spec(const char* id, const char* name, const char* generator,
                      int n_features, int n_classes, long long size,
                      long long seed, const char* param_key, double param_val,
                      const char* description, int rec_rounds, int rec_k_steps,
                      int rec_batch) {
  DatasetSpec s;
  s.id = id;
  s.name = name;
  s.generator = generator;
  s.n_features = n_features;
  s.n_classes = n_classes;
  s.size = size;
  s.seed = seed;
  s.params[param_key] = param_val;
  s.source = "builtin";
  s.description = description;
  s.recommended["rounds"] = rec_rounds;
  s.recommended["k_steps"] = rec_k_steps;
  s.recommended["batch"] = rec_batch;
  return s;
}

const std::vector<DatasetSpec>& builtin_store() {
  static const std::vector<DatasetSpec> kBuiltin = {
      make_spec("builtin:spiral3", "三簇螺旋", "spiral3", 2, 3, DATASET_SIZE,
                DATA_SEED, "noise", 0.3,
                "入门首选：非线性可分，观察 loss 下降最直观。", 20, 20, 64),
      make_spec("builtin:gauss3", "高斯团（三类）", "gauss3", 2, 3, 6000,
                20261109, "spread", 0.6,
                "最简数据：先确认集群与训练链路是否正常。", 10, 10, 64),
      make_spec("builtin:rings4", "同心环（四类）", "rings4", 2, 4, 8000,
                20261110, "noise", 0.12,
                "稍难：四类非线性边界，适合观察更多轮次的效果。", 30, 20, 64),
  };
  return kBuiltin;
}

Dataset empty_dataset(long long total, int n_features, int n_classes) {
  Dataset ds;
  ds.n_features = n_features;
  ds.n_classes = n_classes;
  ds.X.assign(static_cast<size_t>(total * n_features), 0.0f);
  ds.y.assign(static_cast<size_t>(total), 0);
  return ds;
}

Dataset shuffle_dataset(Dataset ds, Rng& rng) {
  const int d = ds.n_features;
  const int total = static_cast<int>(ds.y.size());
  std::vector<int> idx = rng.permutation(total);
  std::vector<float> X(static_cast<size_t>(total * d));
  std::vector<int> y(static_cast<size_t>(total));
  for (int i = 0; i < total; ++i) {
    int src = idx[static_cast<size_t>(i)];
    for (int j = 0; j < d; ++j)
      X[static_cast<size_t>(i * d + j)] =
          ds.X[static_cast<size_t>(src * d + j)];
    y[static_cast<size_t>(i)] = ds.y[static_cast<size_t>(src)];
  }
  ds.X.swap(X);
  ds.y.swap(y);
  return ds;
}

double param_or(const std::map<std::string, double>& params,
                const std::string& key, double def) {
  auto it = params.find(key);
  return it == params.end() ? def : it->second;
}

Dataset gen_spiral3(const DatasetSpec& spec) {
  const long long n = spec.size;
  const double noise = param_or(spec.params, "noise", 0.3);
  const int classes = spec.n_classes;
  const int d = spec.n_features;
  Rng rng(static_cast<uint32_t>(spec.seed));
  const long long per = std::max(1LL, n / classes);
  const long long total = per * classes;
  Dataset ds = empty_dataset(total, d, classes);
  long long pos = 0;
  for (int c = 0; c < classes; ++c) {
    const double angle =
        (static_cast<double>(c) * 2.0 * 3.14159265358979323846) /
        static_cast<double>(std::max(1, classes));
    const double cosA = std::cos(angle);
    const double sinA = std::sin(angle);
    for (long long k = 0; k < per; ++k) {
      const double t = rng.uniform(0.0, 3.14159265358979323846);
      const double r = 1.0 + noise * rng.normal();
      const double bx = r * std::cos(t);
      const double by = r * std::sin(t) * 0.6 + 0.5 * t;
      ds.X[static_cast<size_t>(pos * d)] =
          static_cast<float>(bx * cosA - by * sinA);
      if (d > 1)
        ds.X[static_cast<size_t>(pos * d + 1)] =
            static_cast<float>(bx * sinA + by * cosA);
      ds.y[static_cast<size_t>(pos)] = c;
      ++pos;
    }
  }
  return shuffle_dataset(std::move(ds), rng);
}

Dataset gen_gauss3(const DatasetSpec& spec) {
  const long long n = spec.size;
  const double spread = param_or(spec.params, "spread", 0.6);
  const int classes = spec.n_classes;
  const int d = spec.n_features;
  Rng rng(static_cast<uint32_t>(spec.seed));
  const long long per = std::max(1LL, n / classes);
  const long long total = per * classes;
  Dataset ds = empty_dataset(total, d, classes);
  long long pos = 0;
  for (int c = 0; c < classes; ++c) {
    const double angle = (2.0 * 3.14159265358979323846 * c) /
                         static_cast<double>(std::max(1, classes));
    const double cx = 2.2 * std::cos(angle);
    const double cy = 2.2 * std::sin(angle);
    for (long long k = 0; k < per; ++k) {
      ds.X[static_cast<size_t>(pos * d)] =
          static_cast<float>(cx + spread * rng.normal());
      if (d > 1)
        ds.X[static_cast<size_t>(pos * d + 1)] =
            static_cast<float>(cy + spread * rng.normal());
      ds.y[static_cast<size_t>(pos)] = c;
      ++pos;
    }
  }
  return shuffle_dataset(std::move(ds), rng);
}

Dataset gen_rings4(const DatasetSpec& spec) {
  const long long n = spec.size;
  const double noise = param_or(spec.params, "noise", 0.12);
  const int classes = spec.n_classes;
  const int d = spec.n_features;
  Rng rng(static_cast<uint32_t>(spec.seed));
  const long long per = std::max(1LL, n / classes);
  const long long total = per * classes;
  Dataset ds = empty_dataset(total, d, classes);
  long long pos = 0;
  for (int c = 0; c < classes; ++c) {
    const double radius = 1.0 + 0.9 * c;
    for (long long k = 0; k < per; ++k) {
      const double theta = rng.uniform(0.0, 2.0 * 3.14159265358979323846);
      const double r = radius + noise * rng.normal();
      ds.X[static_cast<size_t>(pos * d)] =
          static_cast<float>(r * std::cos(theta));
      if (d > 1)
        ds.X[static_cast<size_t>(pos * d + 1)] =
            static_cast<float>(r * std::sin(theta));
      ds.y[static_cast<size_t>(pos)] = c;
      ++pos;
    }
  }
  return shuffle_dataset(std::move(ds), rng);
}

}  // namespace

std::vector<DatasetSpec> list_builtin() { return builtin_store(); }

bool get_builtin(const std::string& id, DatasetSpec& out) {
  for (const auto& s : builtin_store()) {
    if (s.id == id) {
      out = s;
      return true;
    }
  }
  return false;
}

DatasetSpec default_spec() { return builtin_store().front(); }

Json spec_to_json(const DatasetSpec& spec) {
  Json j = Json::object();
  j.set("id", Json::string(spec.id));
  j.set("name", Json::string(spec.name));
  j.set("generator", Json::string(spec.generator));
  j.set("n_features", Json::integer(spec.n_features));
  j.set("n_classes", Json::integer(spec.n_classes));
  j.set("size", Json::integer(spec.size));
  j.set("seed", Json::integer(spec.seed));
  Json params = Json::object();
  for (const auto& kv : spec.params)
    params.set(kv.first, Json::number(kv.second));
  j.set("params", params);
  j.set("source", Json::string(spec.source));
  j.set("description", Json::string(spec.description));
  Json rec = Json::object();
  for (const auto& kv : spec.recommended)
    rec.set(kv.first, Json::integer(kv.second));
  j.set("recommended", rec);
  if (!spec.author.empty()) j.set("author", Json::string(spec.author));
  return j;
}

std::string spec_dumps(const DatasetSpec& spec) {
  return spec_to_json(spec).dump();
}

DatasetSpec normalize_spec(const std::string& id) {
  if (id.empty()) return default_spec();
  DatasetSpec spec;
  if (!get_builtin(id, spec))
    throw std::runtime_error("未知数据集：" + id);
  return spec;
}

DatasetSpec normalize_spec(const Json& j) {
  if (j.is_null()) return default_spec();
  if (j.is_string()) return normalize_spec(j.str);
  if (!j.is_object())
    throw std::runtime_error("数据集描述符必须是对象或 id");

  DatasetSpec base = default_spec();
  if (j.has("id") && j.get("id").is_string()) {
    DatasetSpec found;
    if (get_builtin(j.get("id").str, found)) base = found;
  }
  DatasetSpec merged = base;
  if (j.has("id")) merged.id = j.get("id").as_string(base.id);
  if (j.has("name")) merged.name = j.get("name").as_string(base.name);
  if (j.has("generator"))
    merged.generator = j.get("generator").as_string(base.generator);
  if (j.has("description"))
    merged.description = j.get("description").as_string(base.description);
  if (j.has("source")) merged.source = j.get("source").as_string(base.source);
  if (j.has("author")) merged.author = j.get("author").as_string(base.author);

  if (j.has("params") && j.get("params").is_object()) {
    for (const auto& kv : j.get("params").obj) {
      if (kv.second.is_number())
        merged.params[kv.first] = kv.second.num;
      else if (kv.second.is_string())
        merged.params[kv.first] = kv.second.as_double(0.0);
    }
  }
  if (j.has("recommended") && j.get("recommended").is_object()) {
    for (const auto& kv : j.get("recommended").obj)
      merged.recommended[kv.first] = kv.second.as_int(0);
  }

  if (merged.generator != "spiral3" && merged.generator != "gauss3" &&
      merged.generator != "rings4") {
    throw std::runtime_error("不支持的数据集生成器：" +
                             (merged.generator.empty() ? "未指定"
                                                       : merged.generator));
  }
  if (j.has("n_features")) {
    long long v = j.get("n_features").as_int(0);
    merged.n_features = v > 0 ? static_cast<int>(v) : N_FEATURES;
  }
  if (j.has("n_classes")) {
    long long v = j.get("n_classes").as_int(0);
    merged.n_classes = v > 0 ? static_cast<int>(v) : N_CLASSES;
  }
  if (j.has("size")) {
    long long v = j.get("size").as_int(0);
    merged.size = v > 0 ? v : DATASET_SIZE;
  }
  if (j.has("seed")) {
    long long v = j.get("seed").as_int(0);
    merged.seed = v != 0 ? v : DATA_SEED;
  }
  if (merged.name.empty()) merged.name = merged.id.empty() ? "未命名数据集" : merged.id;
  return merged;
}

Dataset make_dataset(const DatasetSpec& spec, long long size_override) {
  DatasetSpec s = spec;
  if (size_override > 0 && size_override != s.size) s.size = size_override;
  if (s.generator == "spiral3") return gen_spiral3(s);
  if (s.generator == "gauss3") return gen_gauss3(s);
  if (s.generator == "rings4") return gen_rings4(s);
  throw std::runtime_error("不支持的数据集生成器：" + s.generator);
}

Dataset shard_dataset(const Dataset& ds, long long offset, long long length) {
  const int d = ds.n_features;
  const long long total = ds.count();
  const long long start = std::max(0LL, offset);
  const long long end = std::min(total, offset + length);
  Dataset out;
  out.n_features = ds.n_features;
  out.n_classes = ds.n_classes;
  if (end <= start) return out;
  out.X.assign(ds.X.begin() + static_cast<ptrdiff_t>(start * d),
               ds.X.begin() + static_cast<ptrdiff_t>(end * d));
  out.y.assign(ds.y.begin() + static_cast<ptrdiff_t>(start),
               ds.y.begin() + static_cast<ptrdiff_t>(end));
  return out;
}

std::string verdict_for(double epochs) {
  if (epochs < 1.0) return "训练量偏少：模型可能还没开始收敛";
  if (epochs > 200.0) return "训练量偏大：小数据集上容易过拟合";
  if (epochs > 50.0) return "训练量充足：注意观察验证集指标是否继续提升";
  return "训练量适中";
}

Estimate estimate_training(const DatasetSpec& spec, int rounds, int k_steps,
                           int batch, int workers) {
  Estimate est;
  const double size = static_cast<double>(spec.size);
  int w = std::max(1, workers);
  int r = std::max(1, rounds);
  int k = std::max(1, k_steps);
  int b = std::max(1, batch);

  const long long steps = static_cast<long long>(r) * k;
  const double samples_per_worker = size / w;
  const double per_round = std::min(size, static_cast<double>(k) * b * w);
  const double epochs = (static_cast<double>(r) * per_round) / size;

  est.dataset_size = spec.size;
  est.workers = w;
  est.steps_total = steps;
  est.steps_per_worker = k;
  est.samples_per_worker = static_cast<long long>(std::floor(samples_per_worker));
  est.samples_per_round = static_cast<long long>(std::floor(per_round));
  est.epochs = std::round(epochs * 100.0) / 100.0;
  est.verdict = verdict_for(epochs);
  return est;
}

}  // namespace mahe
