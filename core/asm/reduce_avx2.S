// MAHE AVX2 内核（GAS, x86-64；GCC / Clang / MinGW 通用，无需 NASM）
// C 原型（与 kernel.cpp 一致）：
//   void mahe_reduce_add_f32_avx2(float* dst, const float* src, size_t n)
//   void mahe_sgd_update_f32_avx2(float* param, const float* grad, size_t n, float lr)
//
// 调用约定：
//   SysV AMD64 : rdi, rsi, rdx, lr -> xmm0
//   Win64      : rcx, rdx, r8,  lr -> xmm3
// 均为叶子函数，无需栈帧。

#if defined(_WIN32) || defined(_WIN64)
#define A1 rcx
#define A2 rdx
#define A3 r8
#define LR xmm3
#else
#define A1 rdi
#define A2 rsi
#define A3 rdx
#define LR xmm0
#endif

#if defined(__APPLE__)
#define MAHE_SYM(x) _##x
#else
#define MAHE_SYM(x) x
#endif

.intel_syntax noprefix
.text

// ---------------------------------------------------------------------------
// void mahe_reduce_add_f32_avx2(float* dst, const float* src, size_t n)
// dst[i] += src[i]
// ---------------------------------------------------------------------------
.p2align 4
.globl MAHE_SYM(mahe_reduce_add_f32_avx2)
MAHE_SYM(mahe_reduce_add_f32_avx2):
    mov     rax, A3
    shr     rax, 5                  // 主循环每次 32 个 float（4×ymm）
    jz      .Lr_tail8
.Lr_loop32:
    vmovups ymm0, [A1]
    vmovups ymm1, [A1+32]
    vmovups ymm2, [A1+64]
    vmovups ymm3, [A1+96]
    vaddps  ymm0, ymm0, [A2]
    vaddps  ymm1, ymm1, [A2+32]
    vaddps  ymm2, ymm2, [A2+64]
    vaddps  ymm3, ymm3, [A2+96]
    vmovups [A1],    ymm0
    vmovups [A1+32], ymm1
    vmovups [A1+64], ymm2
    vmovups [A1+96], ymm3
    add     A1, 128
    add     A2, 128
    dec     rax
    jnz     .Lr_loop32
.Lr_tail8:
    mov     rax, A3
    and     rax, 31
    shr     rax, 3                  // 每次 8 个
    jz      .Lr_tail1
.Lr_loop8:
    vmovups ymm0, [A1]
    vaddps  ymm0, ymm0, [A2]
    vmovups [A1], ymm0
    add     A1, 32
    add     A2, 32
    dec     rax
    jnz     .Lr_loop8
.Lr_tail1:
    and     A3, 7                   // 剩余 <8 个，标量
    jz      .Lr_done
.Lr_loop1:
    vmovss  xmm0, [A1]
    vaddss  xmm0, xmm0, [A2]
    vmovss  [A1], xmm0
    add     A1, 4
    add     A2, 4
    dec     A3
    jnz     .Lr_loop1
.Lr_done:
    vzeroupper
    ret

// ---------------------------------------------------------------------------
// void mahe_sgd_update_f32_avx2(float* param, const float* grad, size_t n, float lr)
// param[i] -= lr * grad[i]
// ---------------------------------------------------------------------------
.p2align 4
.globl MAHE_SYM(mahe_sgd_update_f32_avx2)
MAHE_SYM(mahe_sgd_update_f32_avx2):
    vbroadcastss ymm4, LR           // lr（向量）
    vmovaps xmm5, LR                // lr（标量尾部备份；主循环会覆写 xmm0）
    mov     rax, A3
    shr     rax, 3
    jz      .Ls_tail1
.Ls_loop8:
    vmovups ymm0, [A1]              // param
    vmovups ymm1, [A2]              // grad
    vfnmadd231ps ymm0, ymm1, ymm4   // param -= grad*lr
    vmovups [A1], ymm0
    add     A1, 32
    add     A2, 32
    dec     rax
    jnz     .Ls_loop8
.Ls_tail1:
    and     A3, 7
    jz      .Ls_done
.Ls_loop1:
    vmovss  xmm0, [A1]
    vmovss  xmm1, [A2]
    vfnmadd231ss xmm0, xmm1, xmm5
    vmovss  [A1], xmm0
    add     A1, 4
    add     A2, 4
    dec     A3
    jnz     .Ls_loop1
.Ls_done:
    vzeroupper
    ret

#if defined(__ELF__)
.section .note.GNU-stack,"",@progbits
#endif
