// 确定性伪随机数（mulberry32），与原 JS 实现逐位一致。
#pragma once

#include <cstdint>
#include <vector>

namespace mahe {

class Rng {
 public:
  explicit Rng(uint32_t seed);
  double next();
  double uniform(double lo, double hi);
  double normal();
  int next_int(int max);
  std::vector<int> permutation(int n);

 private:
  uint32_t a_;
};

}  // namespace mahe
