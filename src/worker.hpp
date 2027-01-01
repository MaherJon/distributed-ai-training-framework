// Worker 节点：入网、接收任务、本地多步训练、回传参数差值(Δ)。
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "data.hpp"
#include "mahe/node.hpp"

namespace mahe {

double micro_benchmark();

class WorkerNode {
 public:
  WorkerNode(CoreNode& core, int hidden = 32, uint32_t seed = 0);

  std::atomic<bool> stop_flag{false};

 private:
  void on_message(const Message& msg);
  void handle_task(const Message& msg);
  const Dataset& dataset_for(const DatasetSpec& spec);
  struct LocalResult {
    std::vector<float> delta;
    double loss = 0.0;
  };
  LocalResult train_local(const std::vector<float>& params,
                          const Dataset& shard, int k_steps, int batch,
                          double lr, int n_features, int n_classes);

  CoreNode& core_;
  int hidden_;
  uint32_t seed_;
  std::string dataset_sig_;
  Dataset dataset_;
  bool has_dataset_ = false;
};

}  // namespace mahe
