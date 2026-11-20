/*
 * @Description: Node.js 子进程桥接，调用 script/crypto_util.js 执行 sign/encrypt/decrypt
 */
module;
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#endif
export module qq_music_api:nodejs;

import std;
import :log;

namespace fs = std::filesystem;

#ifdef _WIN32
using WindowsHandle = std::unique_ptr<void, decltype(&CloseHandle)>;

/**
 * 直接启动 Node.js，并读取脚本的标准输出。
 * @param cmd 脚本命令和参数
 * @param input_path 传递给脚本的临时文件路径
 * @return 脚本输出，进程启动失败时返回空值
 */
static std::optional<std::string> runNode(std::string_view cmd, const fs::path &input_path);
#endif

/**
 * 提供操作 nodejs 的一些功能
 */
export namespace nodejs {

// 默认加解密脚本位置
constexpr std::string_view crypto_utils_path = "script/crypto_util.js";

/**
 * RAII 临时文件清理
 */
struct TempFileGuard {
  fs::path path; // 临时文件路径
  explicit TempFileGuard(fs::path p) : path(std::move(p)) {}
  ~TempFileGuard() {
    if (!path.empty()) {
      std::error_code ec;
      fs::remove(path, ec);
    }
  }
  TempFileGuard(const TempFileGuard &) = delete;
  TempFileGuard &operator=(const TempFileGuard &) = delete;
  TempFileGuard(TempFileGuard &&) = delete;
  TempFileGuard &operator=(TempFileGuard &&) = delete;
};

/**
 * 执行 js 脚本, 通过唯一临时文件传递数据
 * @param cmd js指令
 * @param data 传递给js的数据
 */
std::string execute(const std::string_view cmd, const std::string_view data) {
  static std::atomic counter{ 0 };
  const auto unique_path = fs::temp_directory_path() / std::format(
    "qqmusic_node_{}_{}",
    std::hash<std::thread::id>{}(std::this_thread::get_id()),
    counter.fetch_add(1)
  );
  TempFileGuard guard(unique_path);

  {
    std::ofstream ofs(unique_path, std::ios::binary);
    if (!ofs) {
      qqmusic_api::error("无法创建临时文件");
      return {};
    }
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    ofs.flush();
  }

#ifdef _WIN32
  auto result = runNode(cmd, unique_path);
  if (!result) {
    qqmusic_api::error("nodejs 启动失败");
    return {};
  }
  return std::move(*result);
#else
  const std::string command = std::format("node {} \"{}\"", cmd, unique_path.string());
  FILE *pipe = popen(command.c_str(), "r");
  if (!pipe) {
    qqmusic_api::error("nodejs 启动失败");
    return {};
  }

  std::string result;
  char buffer[4096];
  size_t n = 0;
  while ((n = fread(buffer, 1, sizeof(buffer), pipe)) > 0) {
    result.append(buffer, n);
  }
  pclose(pipe);
  return result;
#endif
}

/**
 * 获取发送需要的 sign
 */
std::string get_sign(const std::string_view data) {
  return execute(std::format("{} sign", crypto_utils_path), data);
}

/**
 * 获取加密后的 data
 */
std::string get_encrypt(const std::string_view data) {
  return execute(std::format("{} encrypt", crypto_utils_path), data);
}

/**
 * 将数据解密
 */
std::string get_decrypt(const std::string_view data) {
  return execute(std::format("{} decrypt", crypto_utils_path), data);
}

} // namespace nodejs

#ifdef _WIN32
std::optional<std::string> runNode(const std::string_view cmd, const fs::path &input_path) {
  SECURITY_ATTRIBUTES security{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
  HANDLE read_pipe = nullptr;
  HANDLE write_pipe = nullptr;
  if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
    return std::nullopt;
  }
  WindowsHandle output_reader(read_pipe, CloseHandle);
  WindowsHandle output_writer(write_pipe, CloseHandle);
  if (!SetHandleInformation(output_reader.get(), HANDLE_FLAG_INHERIT, 0)) {
    return std::nullopt;
  }

  const HANDLE null_file = CreateFileW(
    L"NUL",
    GENERIC_READ | GENERIC_WRITE,
    FILE_SHARE_READ | FILE_SHARE_WRITE,
    &security,
    OPEN_EXISTING,
    FILE_ATTRIBUTE_NORMAL,
    nullptr
  );
  if (null_file == INVALID_HANDLE_VALUE) {
    return std::nullopt;
  }
  const WindowsHandle null_stream(null_file, CloseHandle);
  HANDLE error_handle = nullptr;
  const HANDLE parent_error = GetStdHandle(STD_ERROR_HANDLE);
  if (parent_error && parent_error != INVALID_HANDLE_VALUE) {
    const HANDLE self = GetCurrentProcess();
    DuplicateHandle(self, parent_error, self, &error_handle, 0, TRUE, DUPLICATE_SAME_ACCESS);
  }
  const WindowsHandle error_stream(error_handle, CloseHandle);

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = null_stream.get();
  startup.StartupInfo.hStdOutput = output_writer.get();
  startup.StartupInfo.hStdError = error_stream ? error_stream.get() : null_stream.get();

  // 限制句柄继承，避免并发启动的 Node 进程持有彼此的管道写端。
  HANDLE inherited_handles[]{ null_stream.get(), output_writer.get(), error_stream.get() };
  const size_t handle_count = error_stream ? 3 : 2;
  SIZE_T attributes_size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attributes_size);
  std::vector<unsigned char> attributes_buffer(attributes_size);
  startup.lpAttributeList =
    reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes_buffer.data());
  if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &attributes_size)) {
    return std::nullopt;
  }
  const std::unique_ptr<
    std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
    decltype(&DeleteProcThreadAttributeList)>
    attributes(startup.lpAttributeList, DeleteProcThreadAttributeList);
  if (!UpdateProcThreadAttribute(
        attributes.get(),
        0,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        inherited_handles,
        handle_count * sizeof(HANDLE),
        nullptr,
        nullptr
      )) {
    return std::nullopt;
  }

  const auto wide_cmd = fs::path(std::u8string(cmd.begin(), cmd.end())).wstring();
  auto command = std::format(L"node.exe {} \"{}\"", wide_cmd, input_path.native());
  // GUI 进程启动 Node 时不分配控制台，调试时沿用已有控制台。
  const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | (GetConsoleCP() == 0 ? DETACHED_PROCESS : 0);
  PROCESS_INFORMATION child{};
  if (!CreateProcessW(
        nullptr,
        command.data(),
        nullptr,
        nullptr,
        TRUE,
        flags,
        nullptr,
        nullptr,
        &startup.StartupInfo,
        &child
      )) {
    return std::nullopt;
  }
  const WindowsHandle process(child.hProcess, CloseHandle);
  CloseHandle(child.hThread);
  output_writer.reset();

  std::string result;
  char buffer[4096];
  DWORD bytes_read = 0;
  while (ReadFile(output_reader.get(), buffer, sizeof(buffer), &bytes_read, nullptr)
         && bytes_read) {
    result.append(buffer, bytes_read);
  }
  output_reader.reset();
  WaitForSingleObject(process.get(), INFINITE);
  return result;
}
#endif
