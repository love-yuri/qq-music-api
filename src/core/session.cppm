/*
 * @Description: 全局认证会话（QQ 号、cookie、登录状态）
 */
module;
export module qq_music_api:session;

import std;
import :log;

class AuthSession final {
public:
  AuthSession() = default;
  ~AuthSession() = default;

  // 禁止拷贝和移动
  AuthSession(const AuthSession &) = delete;
  AuthSession &operator=(const AuthSession &) = delete;
  AuthSession(AuthSession &&) = delete;
  AuthSession &operator=(AuthSession &&) = delete;

  /**
   * 设置登录 cookie：解析 qq 并刷新登录状态
   * @param content 完整 Cookie 头内容
   */
  void set_cookie(std::string_view content);

  /**
   * 获取cookie里的value
   */
  std::string get_cookie_value(std::string_view name) const;

  /**
   * 获取cookie
   */
  const std::string &cookie() const {
    return cookie_;
  }

  /**
   * 获取qq
   */
  const std::string &qq() const {
    return qq_;
  }

  /**
   * 是否登录
   */
  bool has_login() const {
    return has_login_;
  }

  /**
   * musickey 剩余有效秒数，每次调用实时计算
   * 由 cookie 中 psrf_musickey_createtime + psrf_musickey_expiresin 得出（登录/续期时写入）
   * @return >0 剩余秒数；0 字段缺失（旧 cookie 未带，续期一次后可用）；<0 已过期
   */
  std::int64_t expires_in() const;

  /**
   * 从文件中登录 默认使用 cookie.txt
   */
  void login_from_file(const std::string_view path = "cookie.txt") {
    try {
      const auto size = std::filesystem::file_size(path);
      std::ifstream file(path.data(), std::ios::binary);
      if (!file.is_open()) {
        throw std::runtime_error(std::format("Failed to open file: {}", path));
      }

      std::string content(size, '\0');
      file.read(content.data(), static_cast<long long>(size));
      set_cookie(content);
    } catch (std::exception &e) {
      set_cookie({});
      qqmusic_api::error(std::format("从cookie文件登录失败, msg: {}, path: {}", e.what(), path));
    }
  }

private:
  std::string qq_;         // 用户qq
  std::string cookie_;     // 用户cookie
  bool has_login_ = false; // 是否登录
};

std::string trim_cookie_part(std::string_view value) {
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
    value.remove_prefix(1);
  }
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
    value.remove_suffix(1);
  }
  return std::string(value);
}

std::string normalize_qq(const std::string_view value) {
  std::string qq;
  qq.reserve(value.size());
  for (const char ch : value) {
    if (std::isdigit(static_cast<unsigned char>(ch))) {
      qq.push_back(ch);
    }
  }
  return qq;
}

void AuthSession::set_cookie(const std::string_view content) {
  cookie_ = content;
  qq_.clear();
  has_login_ = false;

  // 加载qq号
  for (const std::string_view name : { "uin", "p_uin", "ptui_loginuin" }) {
    if (auto value = normalize_qq(get_cookie_value(name)); !value.empty()) {
      qq_ = value;
      break;
    }
  }

  if (qq_.empty()) {
    return;
  }

  for (const std::string_view name : { "qm_keyst", "qqmusic_key", "p_skey", "skey" }) {
    if (!get_cookie_value(name).empty()) {
      has_login_ = true;
      break;
    }
  }
}

std::string AuthSession::get_cookie_value(const std::string_view name) const {
  std::size_t pos = 0;
  while (pos < cookie_.size()) {
    const auto end = cookie_.find(';', pos);
    const auto part =
      cookie_.substr(pos, end == std::string_view::npos ? cookie_.size() - pos : end - pos);
    if (const auto eq = part.find('='); eq != std::string_view::npos) {
      const auto key = trim_cookie_part(part.substr(0, eq));
      if (key == name) {
        return trim_cookie_part(part.substr(eq + 1));
      }
    }

    if (end == std::string_view::npos) {
      break;
    }
    pos = end + 1;
  }
  return {};
}

std::int64_t AuthSession::expires_in() const {
  const auto created = get_cookie_value("psrf_musickey_createtime");
  const auto expires = get_cookie_value("psrf_musickey_expiresin");
  if (created.empty() || expires.empty()) {
    return 0;
  }
  try {
    const auto deadline = std::stoll(created) + std::stoll(expires);
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                       std::chrono::system_clock::now().time_since_epoch()
    )
                       .count();
    return deadline - now;
  } catch (...) {
    return 0;
  }
}

AuthSession* instance() {
  static AuthSession auth_session;
  return &auth_session;
}

export AuthSession* qqmusic_session = instance();
