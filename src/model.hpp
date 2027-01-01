// 纯 C++ MLP 训练后端：X → Linear(d,h) → tanh → Linear(h,c) → softmax，交叉熵损失。
// 参数以一维 float32 向量存取（便于汇编内核聚合与网络传输）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mahe {

class MLP {
 public:
  MLP(int d_in, int hidden, int n_classes, uint32_t seed = 0);

  size_t vector_size() const { return vec_.size(); }
  int d_in() const { return d_; }
  int hidden() const { return h_; }
  int n_classes() const { return c_; }

  const std::vector<float>& params() const { return vec_; }
  std::vector<float>& params_mut() { return vec_; }
  void load(const std::vector<float>& vec);  // 维度不符抛 std::runtime_error

  void forward(const float* X, int n, std::vector<float>& probs) const;

  struct GradResult {
    double loss = 0.0;
    std::vector<float> grads;
  };
  GradResult loss_and_grads(const float* X, const int* y, int n) const;

  double accuracy(const float* X, const int* y, int n) const;

 private:
  int d_, h_, c_;
  size_t off_w1_, off_b1_, off_w2_, off_b2_;
  std::vector<float> vec_;
};

}  // namespace mahe
