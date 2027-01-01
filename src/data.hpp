// 数据集注册表：内置可复现数据集 + 统一描述符（spec）。
// 所有节点用同一份描述符在本地生成同一数据集，再按 offset/length 取分片。
#pragma once

#include <map>
#include <string>
#include <vector>

#include "json.hpp"

namespace mahe {

inline constexpr int N_FEATURES = 2;
inline constexpr int N_CLASSES = 3;
inline constexpr long long DATASET_SIZE = 6000;
inline constexpr long long DATA_SEED = 20261108;
inline constexpr const char* DEFAULT_DATASET_ID = "builtin:spiral3";

struct DatasetSpec {
  std::string id;
  std::string name;
  std::string generator;
  int n_features = N_FEATURES;
  int n_classes = N_CLASSES;
  long long size = DATASET_SIZE;
  long long seed = DATA_SEED;
  std::map<std::string, double> params;
  std::string source;
  std::string description;
  std::map<std::string, long long> recommended;
  std::string author;
};

struct Dataset {
  std::vector<float> X;
  std::vector<int> y;
  int n_features = N_FEATURES;
  int n_classes = N_CLASSES;
  long long count() const { return static_cast<long long>(y.size()); }
};

std::vector<DatasetSpec> list_builtin();
bool get_builtin(const std::string& id, DatasetSpec& out);
DatasetSpec default_spec();
DatasetSpec normalize_spec(const Json& j);
DatasetSpec normalize_spec(const std::string& id);
Json spec_to_json(const DatasetSpec& spec);
std::string spec_dumps(const DatasetSpec& spec);

Dataset make_dataset(const DatasetSpec& spec, long long size_override = -1);
Dataset shard_dataset(const Dataset& ds, long long offset, long long length);

struct Estimate {
  long long dataset_size = 0;
  long long workers = 1;
  long long steps_total = 0;
  long long steps_per_worker = 0;
  long long samples_per_worker = 0;
  long long samples_per_round = 0;
  double epochs = 0.0;
  std::string verdict;
};

Estimate estimate_training(const DatasetSpec& spec, int rounds, int k_steps,
                           int batch, int workers);
std::string verdict_for(double epochs);

}  // namespace mahe
