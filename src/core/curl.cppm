/*
 * @Description: Curl 封装，支持 C++23
 */
module;
#include <curl/curl.h>
export module qq_music_api:curl;

import std;
import :log;

/**
 * RAII 封装 curl_slist
 */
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
  const CurlEscapedPtr escaped(
    curl_easy_escape(curl, str.data(), static_cast<int>(str.length()))
  );

  if (!escaped) {
    return std::nullopt;
  }

  return std::string(escaped.get());
}

/**
 * 构建查询字符串
 */
std::optional<std::string> build_query_string(
  CURL *curl,
  const std::vector<std::pair<std::string_view, std::string_view>> &params
) {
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

size_t write_file_callback(const char *contents, const size_t size, const size_t nmemb, void *user) {
  auto *output = static_cast<std::ofstream *>(user);
  const size_t total_size = size * nmemb;
  output->write(contents, static_cast<std::streamsize>(total_size));
  return output->good() ? total_size : 0;
}

/**
 * 构建 headers
 */
CurlSlistPtr build_headers(
  const std::vector<std::pair<std::string_view, std::string_view>> &headers_map,
  const std::optional<std::string_view> &content_type = std::nullopt
) {
  curl_slist *raw_headers = nullptr;

  // 添加用户自定义 headers
  for (const auto &[key, val] : headers_map) {
    std::string header = std::format("{}: {}", key, val);
    raw_headers = curl_slist_append(raw_headers, header.c_str());
  }

  // 添加 Content-Type（如果指定且用户未设置）
  if (content_type) {
    bool has_content_type = false;
    for (const auto &key : headers_map | std::views::keys) {
      if (key == "Content-Type" || key == "content-type") {
        has_content_type = true;
        break;
      }
    }

    if (!has_content_type) {
      const std::string ct = std::format("Content-Type: {}", *content_type);
      raw_headers = curl_slist_append(raw_headers, ct.c_str());
    }
  }

  return CurlSlistPtr(raw_headers);
}

/**
 * Curl 请求错误类型
 */
export enum class CurlError {
  InitFailed,
  PerformFailed,
  EncodeError,
  InvalidParameter,
};

export class Curl final {
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl_{nullptr, curl_easy_cleanup};
  std::string response_data_; // 响应数据

  // 回调函数，用于接收数据
  static size_t write_callback(const char *contents, size_t size, size_t nmemb, Curl *request) {
    const size_t total_size = size * nmemb;
    try {
      request->response_data_.append(contents, total_size);
      return total_size;
    } catch (...) {
      return 0; // 出错时返回 0，curl 会终止传输
    }
  }

public:
  explicit Curl() = default;

  /**
   * 初始化操作
   */
  [[nodiscard]] bool init() {
    curl_.reset(curl_easy_init());
    if (!curl_) {
      qqmusic_api::error("curl 初始化失败!");
      return false;
    }

    // 设置回调函数
    curl_easy_setopt(curl_.get(), CURLOPT_WRITEFUNCTION, &Curl::write_callback);
    curl_easy_setopt(curl_.get(), CURLOPT_WRITEDATA, this);

    // 设置通用选项
    curl_easy_setopt(curl_.get(), CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl_.get(), CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl_.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl_.get(), CURLOPT_SSL_VERIFYHOST, 2L);

    return true;
  }

  /**
   * 执行请求
   * @return 成功返回响应数据，失败返回错误
   */
  [[nodiscard]] std::expected<std::string, CurlError> commit() {
    response_data_.clear();

    if (const auto res = curl_easy_perform(curl_.get()); res != CURLE_OK) {
      qqmusic_api::error("请求失败: {}", curl_easy_strerror(res));
      return std::unexpected(CurlError::PerformFailed);
    }

    return std::move(response_data_);
  }

  /**
   * @return curl 指针
   */
  [[nodiscard]] CURL *get() const noexcept {
    return curl_.get();
  }

  // 禁止拷贝，允许移动
  Curl(const Curl &) = delete;
  Curl &operator=(const Curl &) = delete;
  Curl(Curl &&) noexcept = default;
  Curl &operator=(Curl &&) noexcept = default;
};

export namespace curl {

using KeyValueList = std::vector<std::pair<std::string_view, std::string_view>>;

/**
 * GET 请求
 */
[[nodiscard]] std::expected<std::string, CurlError> get(
  const std::string_view url,
  const KeyValueList &headers_map = {},
  const KeyValueList &params_map = {}
) {
  Curl curl_ptr;
  if (!curl_ptr.init()) {
    return std::unexpected(CurlError::InitFailed);
  }

  const auto curl = curl_ptr.get();
  std::string url_str(url);

  // 构建查询参数
  if (!params_map.empty()) {
    const auto query = build_query_string(curl, params_map);
    if (!query) {
      return std::unexpected(CurlError::EncodeError);
    }

    url_str += (!url_str.contains('?') ? "?" : "&") + *query;
  }

  curl_easy_setopt(curl, CURLOPT_URL, url_str.c_str());

  // 设置 headers
  CurlSlistPtr headers = nullptr;
  if (!headers_map.empty()) {
    headers = build_headers(headers_map);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
  }

  return curl_ptr.commit();
}

/**
 * GET 下载到文件
 */
[[nodiscard]] bool download_to_file(
  const std::string_view url,
  const std::filesystem::path &path,
  const KeyValueList &headers_map = {}
) {
  std::ofstream output(path, std::ios::binary);
  if (!output.is_open()) {
    qqmusic_api::error("打开下载文件失败: {}", path.string());
    return false;
  }

  Curl curl_ptr;
  if (!curl_ptr.init()) {
    return false;
  }

  const auto curl = curl_ptr.get();
  const std::string url_str(url);
  curl_easy_setopt(curl, CURLOPT_URL, url_str.c_str());
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_file_callback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &output);

  CurlSlistPtr headers = nullptr;
  if (!headers_map.empty()) {
    headers = build_headers(headers_map);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
  }

  return curl_ptr.commit().has_value();
}

/**
 * POST 请求（原始数据）
 */
[[nodiscard]] std::expected<std::string, CurlError> post(
  const std::string_view url,
  const std::string_view data,
  const KeyValueList &headers_map = {},
  std::string_view content_type = "application/x-www-form-urlencoded"
) {
  Curl curl_ptr;
  if (!curl_ptr.init()) {
    return std::unexpected(CurlError::InitFailed);
  }

  const auto curl = curl_ptr.get();

  curl_easy_setopt(curl, CURLOPT_URL, url.data());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, data.data());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(data.size()));

  // 设置 headers
  const auto headers = build_headers(headers_map, content_type);
  if (headers) {
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
  }

  return curl_ptr.commit();
}

/**
 * POST 请求（表单数据）
 */
[[nodiscard]] std::expected<std::string, CurlError> post_form(
  const std::string_view url,
  const KeyValueList &form,
  const KeyValueList &headers_map = {}
) {
  Curl curl_ptr;
  if (!curl_ptr.init()) {
    return std::unexpected(CurlError::InitFailed);
  }

  const auto curl = curl_ptr.get();

  const auto post_data = build_query_string(curl, form);
  if (!post_data) {
    return std::unexpected(CurlError::EncodeError);
  }

  return post(url, *post_data, headers_map, "application/x-www-form-urlencoded");
}

/**
 * POST JSON 请求
 */
[[nodiscard]] std::expected<std::string, CurlError> post_json(
  const std::string_view url,
  const std::string_view json_data,
  const KeyValueList &headers_map = {}
) {
  return post(url, json_data, headers_map, "application/json");
}

/**
 * 扩展响应：携带 Set-Cookie 与重定向信息（登录流程用）
 */
struct HttpResult {
  std::string body;                     // 响应体
  std::vector<std::string> set_cookies; // 响应中的 "name=value"（取自 Set-Cookie 头）
  std::string redirect_url;             // follow_redirects=false 时的重定向地址
};

/**
 * 扩展请求选项
 */
struct HttpOptions {
  bool follow_redirects = true;          // 是否自动跟随重定向
  std::vector<std::string> cookies;      // 请求携带的 "name=value" 列表
  KeyValueList params;                   // URL 查询参数
  long timeout_seconds = 30;             // 单次请求超时（秒）
};

namespace detail {

/**
 * 大小写不敏感前缀匹配
 */
bool starts_with_ignore_case(const std::string_view text, const std::string_view prefix) {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(text[i])) !=
        std::tolower(static_cast<unsigned char>(prefix[i]))) {
      return false;
    }
  }
  return true;
}

/**
 * 从响应头中提取 Set-Cookie（仅保留 name=value，截断属性部分）
 */
size_t capture_set_cookie_header(char *buffer, const size_t size, const size_t nitems, void *userdata) {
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

/**
 * 应用扩展选项到 curl 句柄（cookie 引擎、重定向、Set-Cookie 捕获）
 */
void apply_http_options(CURL *curl, const HttpOptions &options, HttpResult &result) {
  // 空 COOKIEFILE 启用 cookie 引擎，便于读取响应 Set-Cookie
  curl_easy_setopt(curl, CURLOPT_COOKIEFILE, "");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, options.follow_redirects ? 1L : 0L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, options.timeout_seconds);

  if (!options.cookies.empty()) {
    std::string header;
    for (std::size_t i = 0; i < options.cookies.size(); ++i) {
      if (i > 0) header += "; ";
      header += options.cookies[i];
    }
    curl_easy_setopt(curl, CURLOPT_COOKIE, header.c_str());
  }

  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, &capture_set_cookie_header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &result.set_cookies);
}

} // namespace detail

/**
 * GET 请求（扩展版）：返回 body、Set-Cookie、重定向地址
 */
[[nodiscard]] std::expected<HttpResult, CurlError> get_ex(
  const std::string_view url,
  const KeyValueList &headers_map = {},
  const HttpOptions &options = {}
) {
  Curl curl_ptr;
  if (!curl_ptr.init()) {
    return std::unexpected(CurlError::InitFailed);
  }

  const auto curl = curl_ptr.get();
  std::string url_str(url);
  if (!options.params.empty()) {
    const auto query = build_query_string(curl, options.params);
    if (!query) {
      return std::unexpected(CurlError::EncodeError);
    }
    url_str += (!url_str.contains('?') ? "?" : "&") + *query;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url_str.c_str());

  HttpResult result;
  detail::apply_http_options(curl, options, result);

  CurlSlistPtr headers = nullptr;
  if (!headers_map.empty()) {
    headers = build_headers(headers_map);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
  }

  auto committed = curl_ptr.commit();
  if (!committed) {
    return std::unexpected(committed.error());
  }
  result.body = std::move(*committed);

  if (!options.follow_redirects) {
    if (char *redirect = nullptr;
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirect) == CURLE_OK && redirect) {
      result.redirect_url = redirect;
    }
  }
  return result;
}

/**
 * POST 表单请求（扩展版）
 */
[[nodiscard]] std::expected<HttpResult, CurlError> post_form_ex(
  const std::string_view url,
  const KeyValueList &form,
  const KeyValueList &headers_map = {},
  const HttpOptions &options = {}
) {
  Curl curl_ptr;
  if (!curl_ptr.init()) {
    return std::unexpected(CurlError::InitFailed);
  }

  const auto curl = curl_ptr.get();
  std::string url_str(url);
  if (!options.params.empty()) {
    const auto query = build_query_string(curl, options.params);
    if (!query) {
      return std::unexpected(CurlError::EncodeError);
    }
    url_str += (!url_str.contains('?') ? "?" : "&") + *query;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url_str.c_str());

  const auto post_data = build_query_string(curl, form);
  if (!post_data) {
    return std::unexpected(CurlError::EncodeError);
  }
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_data->c_str());
  curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(post_data->size()));

  HttpResult result;
  detail::apply_http_options(curl, options, result);

  const auto headers = build_headers(headers_map, "application/x-www-form-urlencoded");
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

  auto committed = curl_ptr.commit();
  if (!committed) {
    return std::unexpected(committed.error());
  }
  result.body = std::move(*committed);

  if (!options.follow_redirects) {
    if (char *redirect = nullptr;
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &redirect) == CURLE_OK && redirect) {
      result.redirect_url = redirect;
    }
  }
  return result;
}

} // namespace curl
