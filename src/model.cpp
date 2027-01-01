#include "model.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

#include "rng.hpp"

namespace mahe {

MLP::MLP(int d_in, int hidden, int n_classes, uint32_t seed)
    : d_(d_in), h_(hidden), c_(n_classes) {
  off_w1_ = 0;
  off_b1_ = static_cast<size_t>(d_) * static_cast<size_t>(h_);
  off_w2_ = off_b1_ + static_cast<size_t>(h_);
  off_b2_ = off_w2_ + static_cast<size_t>(h_) * static_cast<size_t>(c_);
  vec_.assign(off_b2_ + static_cast<size_t>(c_), 0.0f);

  Rng rng(seed);
  double scale1 = std::sqrt(2.0 / static_cast<double>(d_));
  double scale2 = std::sqrt(2.0 / static_cast<double>(h_));
  for (size_t i = 0; i < static_cast<size_t>(d_) * static_cast<size_t>(h_); ++i)
    vec_[off_w1_ + i] = static_cast<float>(rng.normal() * scale1);
  for (size_t i = 0; i < static_cast<size_t>(h_) * static_cast<size_t>(c_); ++i)
    vec_[off_w2_ + i] = static_cast<float>(rng.normal() * scale2);
}

void MLP::load(const std::vector<float>& vec) {
  if (vec.size() != vec_.size())
    throw std::runtime_error("param vector size mismatch: " +
                             std::to_string(vec_.size()) + " != " +
                             std::to_string(vec.size()));
  vec_ = vec;
}

void MLP::forward(const float* X, int n, std::vector<float>& probs) const {
  const int d = d_, h = h_, C = c_;
  const float* W1 = vec_.data() + off_w1_;
  const float* b1 = vec_.data() + off_b1_;
  const float* W2 = vec_.data() + off_w2_;
  const float* b2 = vec_.data() + off_b2_;
  probs.assign(static_cast<size_t>(n) * static_cast<size_t>(C), 0.0f);
  std::vector<double> a1(static_cast<size_t>(h));
  std::vector<double> logits(static_cast<size_t>(C));
  for (int s = 0; s < n; ++s) {
    const float* x = X + static_cast<size_t>(s) * static_cast<size_t>(d);
    for (int j = 0; j < h; ++j) {
      double z = b1[j];
      for (int i = 0; i < d; ++i)
        z += static_cast<double>(x[i]) * static_cast<double>(W1[i * h + j]);
      a1[static_cast<size_t>(j)] = std::tanh(z);
    }
    double max_logit = -std::numeric_limits<double>::infinity();
    for (int c = 0; c < C; ++c) {
      double z = b2[c];
      for (int j = 0; j < h; ++j)
        z += a1[static_cast<size_t>(j)] * static_cast<double>(W2[j * C + c]);
      logits[static_cast<size_t>(c)] = z;
      if (z > max_logit) max_logit = z;
    }
    double sum = 0.0;
    for (int c = 0; c < C; ++c) {
      double e = std::exp(logits[static_cast<size_t>(c)] - max_logit);
      probs[static_cast<size_t>(s) * static_cast<size_t>(C) +
            static_cast<size_t>(c)] = static_cast<float>(e);
      sum += e;
    }
    for (int c = 0; c < C; ++c) {
      size_t idx = static_cast<size_t>(s) * static_cast<size_t>(C) +
                   static_cast<size_t>(c);
      probs[idx] = static_cast<float>(probs[idx] / sum);
    }
  }
}

MLP::GradResult MLP::loss_and_grads(const float* X, const int* y, int n) const {
  const int d = d_, h = h_, C = c_;
  const float* W1 = vec_.data() + off_w1_;
  const float* b1 = vec_.data() + off_b1_;
  const float* W2 = vec_.data() + off_w2_;
  const float* b2 = vec_.data() + off_b2_;

  GradResult res;
  res.grads.assign(vec_.size(), 0.0f);
  float* gW1 = res.grads.data() + off_w1_;
  float* gb1 = res.grads.data() + off_b1_;
  float* gW2 = res.grads.data() + off_w2_;
  float* gb2 = res.grads.data() + off_b2_;

  std::vector<double> a1(static_cast<size_t>(h));
  std::vector<double> logits(static_cast<size_t>(C));
  std::vector<double> probs(static_cast<size_t>(C));
  std::vector<double> dlogits(static_cast<size_t>(C));
  double loss = 0.0;

  for (int s = 0; s < n; ++s) {
    const float* x = X + static_cast<size_t>(s) * static_cast<size_t>(d);
    for (int j = 0; j < h; ++j) {
      double z = b1[j];
      for (int i = 0; i < d; ++i)
        z += static_cast<double>(x[i]) * static_cast<double>(W1[i * h + j]);
      a1[static_cast<size_t>(j)] = std::tanh(z);
    }
    double max_logit = -std::numeric_limits<double>::infinity();
    for (int c = 0; c < C; ++c) {
      double z = b2[c];
      for (int j = 0; j < h; ++j)
        z += a1[static_cast<size_t>(j)] * static_cast<double>(W2[j * C + c]);
      logits[static_cast<size_t>(c)] = z;
      if (z > max_logit) max_logit = z;
    }
    double sum = 0.0;
    for (int c = 0; c < C; ++c) {
      double e = std::exp(logits[static_cast<size_t>(c)] - max_logit);
      probs[static_cast<size_t>(c)] = e;
      sum += e;
    }
    for (int c = 0; c < C; ++c) probs[static_cast<size_t>(c)] /= sum;
    const int label = y[s];
    loss += -std::log(probs[static_cast<size_t>(label)] + 1e-12);
    for (int c = 0; c < C; ++c)
      dlogits[static_cast<size_t>(c)] =
          probs[static_cast<size_t>(c)] - (c == label ? 1.0 : 0.0);

    for (int c = 0; c < C; ++c) {
      const double dl = dlogits[static_cast<size_t>(c)];
      gb2[c] += static_cast<float>(dl);
      for (int j = 0; j < h; ++j)
        gW2[j * C + c] += static_cast<float>(a1[static_cast<size_t>(j)] * dl);
    }
    for (int j = 0; j < h; ++j) {
      double da = 0.0;
      for (int c = 0; c < C; ++c)
        da += dlogits[static_cast<size_t>(c)] *
              static_cast<double>(W2[j * C + c]);
      const double dz =
          da * (1.0 - a1[static_cast<size_t>(j)] * a1[static_cast<size_t>(j)]);
      gb1[j] += static_cast<float>(dz);
      for (int i = 0; i < d; ++i)
        gW1[i * h + j] += static_cast<float>(static_cast<double>(x[i]) * dz);
    }
  }
  const double inv = n > 0 ? 1.0 / static_cast<double>(n) : 0.0;
  for (float& g : res.grads) g = static_cast<float>(static_cast<double>(g) * inv);
  res.loss = n > 0 ? loss / static_cast<double>(n) : 0.0;
  return res;
}

double MLP::accuracy(const float* X, const int* y, int n) const {
  if (n <= 0) return 0.0;
  const int C = c_;
  std::vector<float> probs;
  forward(X, n, probs);
  int hit = 0;
  for (int s = 0; s < n; ++s) {
    int best = 0;
    float best_p = -std::numeric_limits<float>::infinity();
    for (int c = 0; c < C; ++c) {
      float p = probs[static_cast<size_t>(s) * static_cast<size_t>(C) +
                      static_cast<size_t>(c)];
      if (p > best_p) {
        best_p = p;
        best = c;
      }
    }
    if (best == y[s]) ++hit;
  }
  return static_cast<double>(hit) / static_cast<double>(n);
}

}  // namespace mahe
