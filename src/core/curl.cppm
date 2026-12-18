module;

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <curl/curl.h>

export module qq_music_api:curl;

import std;
import :async;

export namespace curl {

/** 查询参数、表单和请求头均由请求持有，挂起期间不借用调用方的数据。 */
struct Field {
  std::string key;   // 字段名
  std::string value; // 字段值

  /** 复制字段内容。
   * @param name 名称
   * @param data 内容
   */
  Field(std::string_view name, std::string_view data) : key(name), value(data) {
  }
};

using KeyValueList = std::vector<Field>;

struct HttpOptions {
  bool follow_redirects = true;       // 登录授权需要手动提取跳转地址
  std::vector<std::string> cookies;   // 登录步骤传递的 Cookie
  KeyValueList params;                // 查询参数
  long timeout_seconds = 30;          // 传输超时
  std::chrono::milliseconds delay {}; // 延迟发起封面和轮询请求
  std::stop_token stop;               // 调用方主动取消
};

struct HttpResult {
  long status = 0;                      // HTTP 状态码，传输失败时为 0
  std::string body;                     // 响应体
  std::vector<std::string> set_cookies; // 响应中的 name=value
  std::string redirect_url;             // 手动处理重定向时的目标地址

  /** 普通请求接受 2xx，手动重定向允许 3xx。 */
  explicit operator bool() const noexcept {
    return status >= 200 && status < 400;
  }
};

} // namespace curl

namespace curl::detail {

using qqmusic_api::detail::Continuation;

struct CurlSlistDeleter {
  void operator()(curl_slist *list) const noexcept {
    if (list) curl_slist_free_all(list);
  }
};

using CurlSlistPtr = std::unique_ptr<curl_slist, CurlSlistDeleter>;

/**
 * RAII 封装 curl escaped string
 */
struct CurlFreeDeleter {
  void operator()(char *ptr) const noexcept {
    if (ptr) curl_free(ptr);
  }
};

using CurlEscapedPtr = std::unique_ptr<char, CurlFreeDeleter>;

/**
 * 安全的 URL 编码
 */
std::optional<std::string> url_encode(CURL *curl, const std::string_view str) {
  if (str.empty()) return std::string {};
  if (str.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return std::nullopt;
  const CurlEscapedPtr escaped(curl_easy_escape(curl, str.data(), static_cast<int>(str.length())));

  if (!escaped) {
    return std::nullopt;
  }

  return std::string(escaped.get());
}

/**
 * 构建查询字符串
 */
std::optional<std::string> build_query_string(CURL *curl, const KeyValueList &params) {
  if (params.empty()) {
    return "";
  }

  std::string result;
  result.reserve(params.size() * 32);

  for (size_t i = 0; i < params.size(); ++i) {
    const auto &[key, val] = params[i];

    auto encoded_key = url_encode(curl, key);
    auto encoded_val = url_encode(curl, val);

    if (!encoded_key || !encoded_val) {
      return std::nullopt;
    }

    if (i > 0) {
      result += "&";
    }
    result += std::format("{}={}", *encoded_key, *encoded_val);
  }

  return result;
}

/**
 * 大小写不敏感前缀匹配
 */
bool starts_with_ignore_case(const std::string_view text, const std::string_view prefix) {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    if (
      std::tolower(static_cast<unsigned char>(text[i]))
      != std::tolower(static_cast<unsigned char>(prefix[i]))
    ) {
      return false;
    }
  }
  return true;
}

/**
 * 从响应头中提取 Set-Cookie（仅保留 name=value，截断属性部分）
 */
size_t capture_set_cookie_header(
  const char *buffer,
  const size_t size,
  const size_t nitems,
  void *userdata
) {
  const size_t total = size * nitems;
  auto *output = static_cast<std::vector<std::string> *>(userdata);

  std::string_view line(buffer, total);
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
    line.remove_suffix(1);
  }

  if (constexpr std::string_view kPrefix = "Set-Cookie:"; starts_with_ignore_case(line, kPrefix)) {
    auto value = line.substr(kPrefix.size());
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
      value.remove_prefix(1);
    }
    if (const auto semi = value.find(';'); semi != std::string_view::npos) {
      value = value.substr(0, semi);
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
      value.remove_suffix(1);
    }
    if (!value.empty()) {
      output->emplace_back(value);
    }
  }
  return total;
}

using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaxRequests = 12;           // 同时传输的请求数量上限
constexpr int kPollMs = 100;                       // 没有网络事件时检查取消状态的间隔
constexpr std::size_t kMaxBytes = 8 * 1024 * 1024; // 单个响应体上限

/** libcurl 的进程级初始化应早于多线程下载。 */
struct CurlRuntime {
  /** 初始化网络资源。 */
  CurlRuntime() {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
      throw std::runtime_error("无法初始化 libcurl");
    }
  }

  /** 在下载线程退出后清理资源。 */
  ~CurlRuntime() {
    curl_global_cleanup();
  }
};

CurlRuntime curl_runtime; // 在网络事件循环创建前初始化 libcurl

/** 所有输入在发起时已经复制，libcurl 使用的地址在传输期间保持稳定。 */
struct Request {
  std::string url;                 // 地址
  KeyValueList headers;            // 请求头
  HttpOptions options;             // 公共参数
  std::optional<std::string> body; // POST 请求体
  KeyValueList form;               // 表单字段
  std::filesystem::path path;      // 非空时流式写入文件
  HttpResult result;               // 请求结果
  Clock::time_point ready_at {};   // 最早建连时间

  /** 请求始终由事件循环处理。 */
  bool await_ready() const noexcept {
    return false;
  }

  template <typename Promise>
  void await_suspend(std::coroutine_handle<Promise> handle);

  /** 将响应移交调用方。 */
  HttpResult await_resume() {
    return std::move(result);
  }
};

/** 每个请求独占一个挂起帧，句柄在释放帧前移出 multi 并销毁。 */
struct Transfer {
  /** 队列节点分配成功后才接管挂起帧，之前的异常由 co_await 传播。 */
  template <typename Promise>
  Transfer(Request &input, std::coroutine_handle<Promise> handle) noexcept :
    request(input), pending(handle) {
  }

  Request &request;                    // 位于挂起帧内的等待器
  Continuation pending;                // 唯一的恢复或销毁权
  CurlSlistPtr headers;                // 保持到 easy 清理完成
  std::filesystem::path temporary;     // 未完成的下载文件
  std::unique_ptr<std::ofstream> file; // 仅下载文件时创建
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy { nullptr,
                                                             curl_easy_cleanup }; // 连接句柄

  /**
   * 初始化请求并加入 libcurl multi。
   * @param multi 仅 I/O 线程操作的传输集合
   */
  bool start(CURLM *multi);

  /** 收集响应并在成功时提交文件。
   * @param code 传输状态
   */
  void finish(CURLcode code);

  /** 取消或失败时清理中间文件。 */
  ~Transfer();
};

/** 用一条事件循环处理全部请求，等待网络期间不占用工作线程。 */
class Client {
public:
  /** 建立可由其他线程唤醒的 multi 事件循环。 */
  Client();

  /** 唤醒并等待 I/O 线程退出，取消剩余请求。 */
  ~Client();

  /**
   * 入队并唤醒 I/O 线程。
   * @param request 帧内的请求
   * @param handle 挂起帧
   */
  template <typename Promise>
  void submit(Request &request, std::coroutine_handle<Promise> handle);

private:
  /** 消费新请求、移除取消的请求并推进网络事件。 */
  void run();

  /** 读取所有已完成的传输，恢复等待请求的协程。 */
  void complete();

  /** 从 multi 移除未完成的传输。 */
  void cancel_all(bool failed = false);

  std::unique_ptr<CURLM, decltype(&curl_multi_cleanup)> multi_ { curl_multi_init(),
                                                                 curl_multi_cleanup }; // 复用连接
  std::mutex mutex_;             // 保护新请求和退出标记
  std::condition_variable wake_; // 没有活动请求时休眠
  bool stopping_ = false;        // 是否正在退出
  std::list<Transfer> incoming_; // 调用线程提交的新请求
  std::list<Transfer> waiting_;  // 等待传输名额，仅 I/O 线程访问
  std::list<Transfer> active_;   // 正在传输，仅 I/O 线程访问
  std::thread worker_;           // 网络事件循环
};

/**
 * 追加响应体，不让分配异常穿过 C 回调边界。
 * @param data 数据起点
 * @param size 每块字节数
 * @param count 块数
 * @param context 当前传输，包含文件或内存缓冲
 */
std::size_t
append_bytes(char *data, const std::size_t size, const std::size_t count, void *context) noexcept {
  auto &entry = *static_cast<Transfer *>(context);
  auto &bytes = entry.request.result.body;
  if (!size || count > std::numeric_limits<std::size_t>::max() / size) return 0;
  try {
    if (entry.file) {
      entry.file->write(data, static_cast<std::streamsize>(size * count));
      return *entry.file ? size * count : 0;
    }
    if (size * count > kMaxBytes - bytes.size()) return 0;
    bytes.append(data, size * count);
    return size * count;
  } catch (...) {
    return 0;
  }
}

/** 禁止 C++ 异常越过 libcurl 的 C 回调边界。
 * @param data 原始头
 * @param size 块大小
 * @param count 块数
 * @param context Cookie 容器
 */
std::size_t
receive_header(char *data, std::size_t size, std::size_t count, void *context) noexcept {
  try {
    return capture_set_cookie_header(data, size, count, context);
  } catch (...) {
    return 0;
  }
}

Transfer::~Transfer() {
  easy.reset();
  if (!temporary.empty()) {
    file.reset();
    std::error_code error;
    std::filesystem::remove(temporary, error);
  }
}

void Transfer::finish(const CURLcode code) {
  auto &result = request.result;
  long status = 0;
  curl_easy_getinfo(easy.get(), CURLINFO_RESPONSE_CODE, &status);
  if (request.options.stop.stop_requested() || pending.expired()) {
    result = {};
    return;
  }
  if (code != CURLE_OK || status < 200 || status >= 400) {
    result = {};
    result.status = code == CURLE_OK ? status : 0;
    return;
  }
  if (status >= 300) {
    char *redirect = nullptr;
    if (
      request.options.follow_redirects || file
      || curl_easy_getinfo(easy.get(), CURLINFO_REDIRECT_URL, &redirect) != CURLE_OK || !redirect
    ) {
      result = {};
      return;
    }
    result.redirect_url = redirect;
  }
  if (file) {
    if (status != 200 || file->tellp() <= 0) return;
    file->close();
    if (!*file) return;
    std::error_code error;
    std::filesystem::rename(temporary, request.path, error);
    if (error) return;
    temporary.clear();
  }
  result.status = status;
}

bool Transfer::start(CURLM *multi) try {
  easy.reset(curl_easy_init());
  auto *const handle = easy.get();
  if (!handle) return false;

  // 头像地址来自服务器，限制初始协议和重定向协议，并保留默认 TLS 证书校验。
#if LIBCURL_VERSION_NUM >= 0x075500
  if (
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https") != CURLE_OK
    || curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, "http,https") != CURLE_OK
  )
    return false;
#else
  constexpr long kProtocols = CURLPROTO_HTTP | CURLPROTO_HTTPS;
  if (
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS, kProtocols) != CURLE_OK
    || curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS, kProtocols) != CURLE_OK
  )
    return false;
#endif
#ifdef __ANDROID__
  // Android 系统 CA 目录无法被静态 OpenSSL 的 CAPATH 校验，优先使用应用解包的 CA bundle
  const auto ca_bundle = std::filesystem::absolute("resources/cacert.pem");
  if (std::filesystem::exists(ca_bundle)) {
    if (curl_easy_setopt(handle, CURLOPT_CAINFO, ca_bundle.c_str()) != CURLE_OK) return false;
  } else {
    const char *ca_path = "/system/etc/security/cacerts";
    if (!std::filesystem::exists(ca_path)) {
      const auto *const apex_path = "/apex/com.android.conscrypt/cacerts";
      if (std::filesystem::exists(apex_path)) ca_path = apex_path;
    }
    if (curl_easy_setopt(handle, CURLOPT_CAPATH, ca_path) != CURLE_OK) return false;
  }
#endif
  auto &options = request.options;
  if (!options.params.empty()) {
    auto query = build_query_string(handle, options.params);
    if (!query) return false;
    request.url += (request.url.contains('?') ? "&" : "?") + *query;
  }
  if (!request.form.empty()) {
    request.body = build_query_string(handle, request.form);
    if (!request.body) return false;
  }
  for (const auto &[key, value] : request.headers) {
    if (
      key.find_first_of("\r\n") != std::string::npos
      || value.find_first_of("\r\n") != std::string::npos
    )
      return false;
    auto *list = curl_slist_append(headers.get(), (key + ": " + value).c_str());
    if (!list) return false;
    headers.release();
    headers.reset(list);
  }
  if (headers && curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get()) != CURLE_OK)
    return false;
  if (!options.cookies.empty()) {
    std::string cookies;
    for (const auto &cookie : options.cookies) {
      if (!cookies.empty()) cookies += "; ";
      cookies += cookie;
    }
    if (
      cookies.find_first_of("\r\n") != std::string::npos
      || curl_easy_setopt(handle, CURLOPT_COOKIE, cookies.c_str()) != CURLE_OK
    )
      return false;
  }
  if (!request.path.empty()) {
    static std::uint64_t serial = 0; // 仅事件循环线程分配文件名
    auto path = request.path;
    path += std::format(".{}.{}.part", Clock::now().time_since_epoch().count(), ++serial);
    file = std::make_unique<std::ofstream>(path, std::ios::binary | std::ios::noreplace);
    if (!*file) return false;
    temporary = std::move(path);
  }
  if (request.body &&
      (curl_easy_setopt(handle, CURLOPT_POSTFIELDS, request.body->data()) != CURLE_OK ||
       curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body->size())) != CURLE_OK))
    return false;
  return curl_easy_setopt(handle, CURLOPT_URL, request.url.c_str()) == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L) == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, options.follow_redirects ? 1L : 0L)
              == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_TIMEOUT, options.timeout_seconds) == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, &append_bytes) == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_WRITEDATA, this) == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_COOKIEFILE, "") == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_HEADERFUNCTION, &receive_header) == CURLE_OK
         && curl_easy_setopt(handle, CURLOPT_HEADERDATA, &request.result.set_cookies) == CURLE_OK
         && curl_multi_add_handle(multi, handle) == CURLM_OK;
} catch (...) {
  return false;
}

Client::Client() {
  if (!multi_) throw std::runtime_error("无法创建网络事件循环");
  worker_ = std::thread([this] {
    run();
  });
}

Client::~Client() {
  {
    const std::lock_guard lock(mutex_);
    stopping_ = true;
  }
  wake_.notify_one();
  curl_multi_wakeup(multi_.get());
  worker_.join();
}

template <typename Promise>
void Client::submit(Request &request, std::coroutine_handle<Promise> handle) {
  {
    const std::lock_guard lock(mutex_);
    if (stopping_) throw std::runtime_error("网络事件循环正在退出");
    incoming_.emplace_back(request, handle);
    if (incoming_.size() > 1) return; // 首个请求已负责唤醒事件循环
  }
  wake_.notify_one();
  curl_multi_wakeup(multi_.get());
}

void Client::complete() {
  int remaining = 0;
  while (auto *message = curl_multi_info_read(multi_.get(), &remaining)) {
    if (message->msg != CURLMSG_DONE) continue;
    const auto it = std::ranges::find_if(active_, [message](const Transfer &entry) {
      return entry.easy.get() == message->easy_handle;
    });
    if (it == active_.end()) continue;
    try {
      it->finish(message->data.result);
    } catch (...) {
      it->request.result = {};
    }
    // 解除所有 libcurl 回调后才能恢复或销毁帧。
    curl_multi_remove_handle(multi_.get(), it->easy.get());
    auto pending = std::move(it->pending);
    active_.erase(it);
    std::move(pending).resume();
  }
}

void Client::cancel_all(const bool failed) {
  for (auto &entry : active_) curl_multi_remove_handle(multi_.get(), entry.easy.get());
  if (failed) {
    for (auto &entry : active_) {
      entry.easy.reset();
      entry.request.result = {};
      std::move(entry.pending).resume();
    }
    for (auto &entry : waiting_) std::move(entry.pending).resume();
  }
  active_.clear();
  waiting_.clear();
}

void Client::run() {
  while (true) {
    {
      std::unique_lock lock(mutex_);
      if (active_.empty() && waiting_.empty()) {
        wake_.wait(lock, [this] {
          return stopping_ || !incoming_.empty();
        });
      }
      waiting_.splice(waiting_.end(), incoming_);
      if (stopping_) break;
    }

    // 控件销毁时释放整条协程链，显式停止时返回失败响应让调用方正常退出。
    for (auto *queue : { &active_, &waiting_ }) {
      for (auto it = queue->begin(); it != queue->end();) {
        if (!it->pending.expired() && !it->request.options.stop.stop_requested()) {
          ++it;
          continue;
        }
        if (it->easy) curl_multi_remove_handle(multi_.get(), it->easy.get());
        it->request.result = {};
        auto pending = std::move(it->pending);
        it = queue->erase(it);
        std::move(pending).resume();
      }
    }
    const auto now = Clock::now();
    auto next = now + std::chrono::milliseconds(kPollMs);
    for (auto it = waiting_.begin(); it != waiting_.end() && active_.size() < kMaxRequests;) {
      auto entry = it++;
      if (entry->request.ready_at > now) {
        next = std::min(next, entry->request.ready_at);
      } else if (entry->start(multi_.get())) {
        active_.splice(active_.end(), waiting_, entry);
      } else {
        entry->easy.reset();
        std::move(entry->pending).resume();
        waiting_.erase(entry);
      }
    }
    if (active_.empty() && waiting_.empty()) continue;
    const auto before = active_.size();
    int running = 0;
    if (curl_multi_perform(multi_.get(), &running) != CURLM_OK) {
      cancel_all(true);
      continue;
    }
    complete();
    if (active_.size() < before) continue;
    // multi_poll 在没有活动连接时也可由新请求唤醒，不阻塞其他接口。
    const auto timeout = std::chrono::ceil<std::chrono::milliseconds>(next - Clock::now()).count();
    if (
      timeout > 0
      && curl_multi_poll(multi_.get(), nullptr, 0, static_cast<int>(timeout), nullptr) != CURLM_OK
    ) {
      cancel_all(true);
    }
  }
  cancel_all();
}

/** 所有协程类型共用一个网络事件循环和连接池。 */
Client &client() {
  static Client instance; // 首次请求时启动
  return instance;
}

template <typename Promise>
void Request::await_suspend(std::coroutine_handle<Promise> handle) {
  client().submit(*this, handle);
}

/** 所有 HTTP 操作共享同一个挂起点。
 * @param request 独占的请求和响应缓冲
 */
qqmusic_api::Async<HttpResult> perform(Request request) {
  request.ready_at = Clock::now() + request.options.delay;
  co_return co_await request;
}

} // namespace curl::detail

export namespace curl {

/** 发起 GET 请求。
 * @param url 地址
 * @param headers 请求头
 * @param options 查询参数与传输选项
 */
qqmusic_api::Async<HttpResult>
get(std::string_view url, KeyValueList headers = {}, HttpOptions options = {}) {
  return detail::perform({ std::string(url), std::move(headers), std::move(options) });
}

/** 发送二进制或 JSON 请求，默认使用 libcurl 的表单类型。
 * @param url 地址
 * @param body 请求体
 * @param headers 请求头
 * @param options 传输选项
 */
qqmusic_api::Async<HttpResult>
post(std::string_view url, std::string body, KeyValueList headers = {}, HttpOptions options = {}) {
  return detail::perform(
    { std::string(url), std::move(headers), std::move(options), std::move(body) }
  );
}

/** 发送 URL 编码表单。
 * @param url 地址
 * @param form 表单字段
 * @param headers 请求头
 * @param options 传输选项
 */
qqmusic_api::Async<HttpResult> post_form(
  std::string_view url,
  KeyValueList form,
  KeyValueList headers = {},
  HttpOptions options = {}
) {
  return detail::perform(
    { std::string(url), std::move(headers), std::move(options), std::string {}, std::move(form) }
  );
}

/** 流式下载，成功后原子替换目标文件。
 * @param url 地址
 * @param path 目标文件
 * @param options 传输选项
 */
qqmusic_api::Async<HttpResult>
download_to_file(std::string_view url, std::filesystem::path path, HttpOptions options = {}) {
  if (path.empty()) throw std::invalid_argument("缺少下载路径");
  return detail::perform({ std::string(url), {}, std::move(options), {}, {}, std::move(path) });
}

} // namespace curl
