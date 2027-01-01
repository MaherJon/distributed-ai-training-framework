// Master / 参数服务器：加权分片派发、Δ 加权聚合（汇编内核）、评估与检查点。
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "data.hpp"
#include "json.hpp"
#include "mahe/node.hpp"

namespace mahe {

struct MasterEvent {
  std::string type;  // round / node_join / node_dead / node_removed / train_start / train_end
  uint32_t id = 0;
  std::string name;
  uint32_t cores = 0;
  double score = 1.0;
  int round = 0;
  int workers = 0;
  double eval_loss = 0.0;
  double eval_acc = 0.0;
  long long alive = 0;
  int rounds = 0;
  std::string dataset;
  std::string reason;
};

struct DeltaEntry {
  long long n = 0;
  std::vector<float> delta;
  Json meta;
};

class ParameterServer {
 public:
  explicit ParameterServer(size_t vec_size) : params(vec_size, 0.0f) {}
  void aggregate(const std::vector<DeltaEntry>& deltas);
  std::vector<float> params;
  int round = 0;
};

struct TrainOptions {
  int rounds = 20;
  int k_steps = 20;
  int batch = 64;
  double lr = 0.5;
  int min_workers = 1;
  std::string ckpt_path;
  int ckpt_every = 5;
  bool has_dataset = false;
  DatasetSpec dataset;
  double wait_timeout_s = 300.0;
};

class MasterNode {
 public:
  using EventHandler = std::function<void(const MasterEvent&)>;

  MasterNode(CoreNode& core, int hidden, const DatasetSpec& dataset,
             EventHandler on_event = nullptr);
  ~MasterNode();

  bool set_dataset(const DatasetSpec& spec);
  bool kick(uint32_t node_id);
  std::vector<uint32_t> clear_nodes();
  std::vector<NodeInfo> nodes() const;
  bool wait_workers(int min_workers, double timeout_s);
  bool train(const TrainOptions& opts);

  std::atomic<bool> stop_flag{false};
  int current_round() const { return ps_.round; }
  const std::vector<float>& params() const { return ps_.params; }
  const DatasetSpec& dataset() const { return dataset_; }
  CoreNode& core() { return core_; }

 private:
  struct RoundStat {
    int round = 0;
    int workers = 0;
    double eval_loss = 0.0;
    double eval_acc = 0.0;
    long long alive = 0;
  };

  void on_message(uint32_t node_id, const Message& msg);
  void emit(const MasterEvent& ev);
  void build_model();
  std::optional<RoundStat> train_round(int k_steps, int batch, double lr,
                                       double quorum_ratio = 0.8,
                                       double round_timeout_s = 120.0);
  const Dataset& eval_dataset();

  CoreNode& core_;
  int hidden_;
  EventHandler on_event_;
  DatasetSpec dataset_;
  std::mutex delta_mtx_;
  std::map<int, std::vector<DeltaEntry>> round_deltas_;
  std::mutex eval_mtx_;
  std::string eval_sig_;
  Dataset eval_ds_;
  bool has_eval_ = false;
  ParameterServer ps_{0};
};

}  // namespace mahe
