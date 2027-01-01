// MAHE 单一可执行入口：所有角色（Master / Worker / 控制台 / 扫描 / 部署）集成在一个原生二进制内。
#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "cli.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

int main(int argc, char** argv) {
#ifdef _WIN32
  // Windows 控制台使用 UTF-8，避免中文输出乱码
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
#endif
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);

  std::vector<std::string> args;
  args.reserve(static_cast<size_t>(argc > 0 ? argc - 1 : 0));
  for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

  try {
    return mahe::run_cli(args);
  } catch (const std::exception& e) {
    std::cerr << "[ERROR] " << e.what() << '\n';
    return 1;
  }
}
