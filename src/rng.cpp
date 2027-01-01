#include "rng.hpp"

#include <cmath>

namespace mahe {

Rng::Rng(uint32_t seed) : a_(seed ? seed : 0x9e3779b9u) {}

double Rng::next() {
  a_ += 0x6d2b79f5u;
  uint32_t t = (a_ ^ (a_ >> 15)) * (1u | a_);
  t = (t + (t ^ (t >> 7)) * (61u | t)) ^ t;
  return static_cast<double>(t ^ (t >> 14)) / 4294967296.0;
}

double Rng::uniform(double lo, double hi) { return lo + (hi - lo) * next(); }

double Rng::normal() {
  double u = 0.0, v = 0.0;
  while (u == 0.0) u = next();
  while (v == 0.0) v = next();
  return std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * 3.14159265358979323846 * v);
}

int Rng::next_int(int max) {
  return static_cast<int>(std::floor(next() * max));
}

std::vector<int> Rng::permutation(int n) {
  std::vector<int> arr(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) arr[static_cast<size_t>(i)] = i;
  for (int i = n - 1; i > 0; --i) {
    int j = static_cast<int>(std::floor(next() * (i + 1)));
    int tmp = arr[static_cast<size_t>(i)];
    arr[static_cast<size_t>(i)] = arr[static_cast<size_t>(j)];
    arr[static_cast<size_t>(j)] = tmp;
  }
  return arr;
}

}  // namespace mahe
