/*
 * @Description: 认证 API 内部实现（QQ 扫码登录、凭证续期、过期检测）
 */
module;
#include "core/json_utils.hpp"
export module qq_music_api:auth_detail;

import std;
import :session;
import :crypto;
import :curl;
import :auth_result;

namespace qqmusic_api::auth::detail {

// ---------- 常量 ----------

constexpr std::string_view kUserAgent =
  "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
  "Chrome/131.0.0.0 Safari/537.36";
constexpr std::string_view kPtLoginReferer = "https://xui.ptlogin2.qq.com/";
constexpr std::string_view kYReferer = "https://y.qq.com/";
constexpr std::string_view kProfileReferer = "https://y.qq.com/n/ryqq_v2/profile";
constexpr std::string_view kMusicCGI = "https://u.y.qq.com/cgi-bin/musicu.fcg";
constexpr auto kQrPollInterval = std::chrono::milliseconds(1500);
constexpr auto kQrTimeout = std::chrono::seconds(180);

// ---------- 小工具 ----------

std::string json_escape(const std::string_view value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (const char ch : value) {
    switch (ch) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(ch) < 0x20) {
          out += std::format("\\u{:04x}", static_cast<unsigned char>(ch));
        } else {
          out += ch;
        }
    }
  }
  return out;
}

/**
 * 生成 0~1 的随机小数字符串（ptqrshow 的 t 参数）
 */
std::string random_fraction() {
  thread_local std::mt19937_64 engine { std::random_device {}() };
  std::uniform_real_distribution dist(0.0, 1.0);
  return std::format("{:.16f}", dist(engine));
}

/**
 * 随机不透明 token（authorize 的 ui 参数）
 */
std::string random_token() {
  thread_local std::mt19937_64 engine { std::random_device {}() };
  return std::format("{:016x}", engine());
}

std::string now_millis() {
  return std::to_string(
    std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()
    )
      .count()
  );
}

std::string url_decode(const std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size()) {
      const std::string hex(value.substr(i + 1, 2));
      char *end = nullptr;
      const auto decoded = std::strtoul(hex.c_str(), &end, 16);
      if (end != nullptr && *end == '\0') {
        out += static_cast<char>(decoded);
        i += 2;
        continue;
      }
    }
    out += value[i] == '+' ? ' ' : value[i];
  }
  return out;
}

/**
 * 从 URL 查询串中提取参数（name= 前需为 ? 或 &）
 */
std::string extract_query_param(const std::string_view url, const std::string_view name) {
  std::size_t pos = 0;
  while ((pos = url.find(name, pos)) != std::string_view::npos) {
    const bool at_boundary = pos == 0 || url[pos - 1] == '?' || url[pos - 1] == '&';
    const auto after = pos + name.size();
    if (at_boundary && after < url.size() && url[after] == '=') {
      auto value_start = after + 1;
      auto value_end = url.find('&', value_start);
      if (value_end == std::string_view::npos) {
        value_end = url.size();
      }
      return url_decode(url.substr(value_start, value_end - value_start));
    }
    pos = after;
  }
  return {};
}

/**
 * 从 Set-Cookie 列表（"name=value"）中取指定名称的值
 */
std::string
cookie_pair_value(const std::vector<std::string> &set_cookies, const std::string_view name) {
  for (const auto &pair : set_cookies) {
    if (pair.starts_with(name) && pair.size() > name.size() && pair[name.size()] == '=') {
      return pair.substr(name.size() + 1);
    }
  }
  return {};
}

std::string trim_view(std::string_view value) {
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
    value.remove_prefix(1);
  }
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
    value.remove_suffix(1);
  }
  return std::string(value);
}

std::vector<std::pair<std::string, std::string>> parse_cookie_pairs(const std::string_view cookie) {
  std::vector<std::pair<std::string, std::string>> pairs;
  std::size_t pos = 0;
  while (pos < cookie.size()) {
    const auto end = cookie.find(';', pos);
    const auto part =
      cookie.substr(pos, end == std::string_view::npos ? cookie.size() - pos : end - pos);
    if (const auto eq = part.find('='); eq != std::string_view::npos) {
      auto key = trim_view(part.substr(0, eq));
      auto value = trim_view(part.substr(eq + 1));
      if (!key.empty()) {
        pairs.emplace_back(std::move(key), std::move(value));
      }
    }
    if (end == std::string_view::npos) {
      break;
    }
    pos = end + 1;
  }
  return pairs;
}

/**
 * 以 base 为底合并更新 cookie 对（同名覆盖，未提及的保留），序列化为 Cookie 头
 */
std::string merge_cookie(
  const std::string_view base,
  const std::vector<std::pair<std::string, std::string>> &updates
) {
  auto pairs = parse_cookie_pairs(base);
  for (const auto &[name, value] : updates) {
    bool found = false;
    for (auto &pair : pairs) {
      if (pair.first == name) {
        pair.second = value;
        found = true;
        break;
      }
    }
    if (!found) {
      pairs.emplace_back(name, value);
    }
  }

  std::string out;
  for (std::size_t i = 0; i < pairs.size(); ++i) {
    if (i > 0) {
      out += "; ";
    }
    out += pairs[i].first;
    out += '=';
    out += pairs[i].second;
  }
  return out;
}

// ---------- CGI 响应模型 ----------

using JsonNumber = std::variant<std::int64_t, std::string>;

std::int64_t json_int(const JsonNumber &value) {
  if (const auto *number = std::get_if<std::int64_t>(&value)) {
    return *number;
  }
  try {
    return std::stoll(std::get<std::string>(value));
  } catch (...) {
    return 0;
  }
}

std::string json_str(const JsonNumber &value) {
  if (const auto *number = std::get_if<std::int64_t>(&value)) {
    return std::to_string(*number);
  }
  return std::get<std::string>(value);
}

/**
 * QQLogin / Login 返回的凭证数据（字段名与服务端 JSON 一致）
 */
struct LoginData {
  std::string openid;
  std::string refresh_token;
  std::string access_token;
  std::string unionid;
  std::string musickey;
  std::string str_musicid;
  std::string refresh_key;
  JsonNumber expired_at {};
  JsonNumber musicid {};
  JsonNumber musickeyCreateTime {};
  JsonNumber loginType {};
  JsonNumber keyExpiresIn {};
  JsonNumber needRefreshKeyIn {};
};

struct LoginReq {
  int code {};
  LoginData data;
};

struct LoginResp {
  int code {};
  LoginReq req_1;
};

/**
 * 服务端错误码 → 可读信息（对齐 L-1124 的错误分类）
 */
std::string login_error_message(const int code) {
  switch (code) {
    case 0: return "";
    case 1000:
    case 104401:
    case 104400: return "登录已过期";
    case 20261: return "登录参数错误";
    case 20271: return "验证码错误";
    case 20272: return "账号绑定异常";
    case 20274: return "账号绑定缺失";
    case 20277:
    case 20278: return "账号受限";
    case 20279: return "设备受限";
    case 20450: return "账号已被封禁";
    case 104604: return "请求过于频繁";
    case 10006: return "凭证已失效";
    default: return std::format("登录失败 code={}", code);
  }
}

/**
 * 发送登录类 CGI（明文 JSON POST 到 musicu.fcg）
 * 外层 code 非 0 视为全局失败，否则取 req_1 内层 code
 */
std::expected<LoginResp, std::string> post_login_cgi(const std::string_view payload) {
  const curl::KeyValueList headers = {
    { "user-agent", kUserAgent },
    { "referer", kYReferer },
  };
  const auto raw = curl::post_json(kMusicCGI, payload, headers);
  if (!raw) {
    return std::unexpected("网络请求失败");
  }

  auto parsed = read_json<LoginResp, kSkipNullOptions>(*raw);
  if (parsed.code == 0 && parsed.req_1.code != 0) {
    parsed.code = parsed.req_1.code;
  }
  return parsed;
}

// ---------- 凭证 → cookie ----------

/**
 * 将凭证字段合并进现有 cookie（空值不覆盖），返回完整 Cookie 头
 * @param base 现有 cookie（保留 p_skey 等未提及字段）
 * @param p_skey check_sig 阶段取得的 p_skey，空则不更新
 */
std::string build_credential_cookie(
  const std::string_view base,
  const LoginData &data,
  const std::string_view p_skey = {}
) {
  std::vector<std::pair<std::string, std::string>> updates;

  if (const auto musicid = json_str(data.musicid); !musicid.empty()) {
    updates.emplace_back("uin", musicid);
  }
  if (!data.musickey.empty()) {
    updates.emplace_back("qm_keyst", data.musickey);
    updates.emplace_back("qqmusic_key", data.musickey);
  }

  const auto put = [&updates](const std::string_view name, const std::string_view value) {
    if (!value.empty()) {
      updates.emplace_back(std::string(name), std::string(value));
    }
  };
  put("psrf_qqopenid", data.openid);
  put("psrf_qqaccess_token", data.access_token);
  put("psrf_qqrefresh_token", data.refresh_token);
  put("psrf_qqunionid", data.unionid);
  put("psrf_access_token_expiresAt", json_str(data.expired_at));
  put("psrf_musickey_createtime", json_str(data.musickeyCreateTime));
  put("psrf_musickey_expiresin", json_str(data.keyExpiresIn));
  put("psrf_musickey_needrefreshin", json_str(data.needRefreshKeyIn));
  put("login_type", json_str(data.loginType));
  if (!p_skey.empty()) {
    updates.emplace_back("p_skey", std::string(p_skey));
  }

  return merge_cookie(base, updates);
}

// ---------- 扫码登录 ----------

struct QrSession {
  QrState state { QrState::Waiting };
  std::string message;
  bool has_credential { false };
  std::string cookie;
  std::string qq;
};

std::mutex g_session_mutex;
std::optional<std::jthread> g_poll_thread;
QrSession g_session;
QrStatusCallback g_on_update; // 状态变化回调，由 login() 注入

/**
 * 停止轮询线程并等待其退出（jthread 析构自动 request_stop + join）
 */
void cancel_impl() {
  g_poll_thread.reset();
}

/**
 * 应用状态变更；仅当 (state, message) 实际变化时，在锁外触发回调
 * 回调运行在轮询线程上，UI 需自行切换到主线程
 */
void update_session(const std::function<void(QrSession &)> &mutator) {
  QrStatusCallback callback;
  std::optional<QrStatus> status;
  {
    std::lock_guard lock(g_session_mutex);
    const auto prev_state = g_session.state;
    const auto prev_message = g_session.message;
    mutator(g_session);
    if (g_session.state != prev_state || g_session.message != prev_message) {
      status = QrStatus {
        .state = g_session.state,
        .message = g_session.message,
        .has_credential = g_session.has_credential,
        .cookie = g_session.cookie,
        .qq = g_session.qq,
      };
      callback = g_on_update;
    }
  }
  if (callback && status) {
    callback(*status);
  }
}

/**
 * 可中断休眠：stop 请求时提前返回 false
 */
bool sleep_interruptible(const std::chrono::milliseconds duration, const std::stop_token &stop) {
  const auto deadline = std::chrono::steady_clock::now() + duration;
  while (!stop.stop_requested()) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return false;
}

struct QrCallback {
  int code {};
  std::string redirect; // 成功时的跳转 URL（含 uin / ptsigx）
};

/**
 * 解析 ptqrlogin 响应中的 CB('code', ..., 'url', ...) 调用
 */
std::optional<QrCallback> parse_qr_callback(const std::string_view body) {
  const auto cb = body.find("CB(");
  if (cb == std::string_view::npos) {
    return std::nullopt;
  }

  std::vector<std::string> args;
  auto pos = cb + 3;
  while (pos < body.size() && body[pos] != ')') {
    while (pos < body.size()
           && (std::isspace(static_cast<unsigned char>(body[pos])) || body[pos] == ',')) {
      ++pos;
    }
    if (pos >= body.size() || body[pos] == ')') {
      break;
    }

    std::string arg;
    if (body[pos] == '\'') {
      ++pos;
      while (pos < body.size() && body[pos] != '\'') {
        if (body[pos] == '\\' && pos + 1 < body.size()) {
          arg += body[pos + 1];
          pos += 2;
          continue;
        }
        arg += body[pos++];
      }
      if (pos < body.size()) {
        ++pos; // 跳过收尾引号
      }
    } else {
      while (pos < body.size() && body[pos] != ',' && body[pos] != ')') {
        arg += body[pos++];
      }
      arg = trim_view(arg);
    }
    args.push_back(std::move(arg));
  }

  if (args.empty()) {
    return std::nullopt;
  }
  try {
    return QrCallback { std::stoi(args[0]), args.size() >= 3 ? args[2] : std::string {} };
  } catch (...) {
    return std::nullopt;
  }
}

/**
 * 扫码成功后完成鉴权链：check_sig → authorize → QQLogin 换凭证
 * 成功时凭证已写入 qqmusic_session（不落盘）
 */
std::expected<void, std::string>
complete_qr_login(const std::string &uin, const std::string &sigx) {
  // 1. check_sig 换 p_skey
  const std::string check_sig_url = "https://ssl.ptlogin2.graph.qq.com/check_sig";
  const std::string login_jump = "https://graph.qq.com/oauth2.0/login_jump";
  curl::HttpOptions check_options;
  check_options.follow_redirects = false;
  check_options.params = {
    { "uin", uin },       { "pttype", "1" },        { "service", "ptqrlogin" },
    { "nodirect", "0" },  { "ptsigx", sigx },       { "s_url", login_jump },
    { "ptlang", "2052" }, { "ptredirect", "100" },  { "aid", "716027609" },
    { "daid", "383" },    { "j_later", "0" },       { "low_login_hour", "0" },
    { "regmaster", "0" }, { "pt_login_type", "3" }, { "pt_aid", "0" },
    { "pt_aaid", "16" },  { "pt_light", "0" },      { "pt_3rd_aid", "100497308" },
  };
  const curl::KeyValueList pt_headers = {
    { "referer", kPtLoginReferer },
    { "user-agent", kUserAgent },
  };
  auto check_resp = curl::get_ex(check_sig_url, pt_headers, check_options);
  if (!check_resp) {
    return std::unexpected("check_sig 请求失败");
  }
  const auto p_skey = cookie_pair_value(check_resp->set_cookies, "p_skey");
  if (p_skey.empty()) {
    return std::unexpected("获取 p_skey 失败");
  }

  // 2. authorize 换 code
  const std::string g_tk = std::to_string(crypto::hash33(p_skey, 5381));
  const std::string auth_time = now_millis();
  const std::string ui = random_token();
  const std::string redirect_uri =
    "https://y.qq.com/portal/wx_redirect.html?login_type=1&surl=https://y.qq.com/";
  const curl::KeyValueList authorize_form = {
    { "response_type", "code" },
    { "client_id", "100497308" },
    { "redirect_uri", redirect_uri },
    { "scope", "get_user_info,get_app_friends" },
    { "state", "state" },
    { "switch", "" },
    { "from_ptlogin", "1" },
    { "src", "1" },
    { "update_auth", "1" },
    { "openapi", "1010_1030" },
    { "g_tk", g_tk },
    { "auth_time", auth_time },
    { "ui", ui },
  };
  curl::HttpOptions authorize_options;
  authorize_options.follow_redirects = false;
  authorize_options.cookies = check_resp->set_cookies;
  auto authorize_resp = curl::post_form_ex(
    "https://graph.qq.com/oauth2.0/authorize", authorize_form, pt_headers, authorize_options
  );
  if (!authorize_resp) {
    return std::unexpected("authorize 请求失败");
  }
  const auto code = extract_query_param(authorize_resp->redirect_url, "code");
  if (code.empty()) {
    return std::unexpected("获取授权 code 失败");
  }

  // 3. QQLogin 换完整凭证
  const std::string payload = std::format(
    R"({{"req_1":{{"module":"QQConnectLogin.LoginServer","method":"QQLogin","param":{{"code":"{}"}},"comm":{{"tmeLoginType":2}}}}}})",
    json_escape(code)
  );
  auto cgi_resp = post_login_cgi(payload);
  if (!cgi_resp) {
    return std::unexpected(cgi_resp.error());
  }
  if (cgi_resp->code != 0) {
    return std::unexpected(login_error_message(cgi_resp->code));
  }
  const auto &data = cgi_resp->req_1.data;
  if (data.musickey.empty()) {
    return std::unexpected("凭证缺少 musickey");
  }

  // 4. 写入认证会话（仅内存，落盘交给调用方）
  qqmusic_session->set_cookie(build_credential_cookie(qqmusic_session->cookie(), data, p_skey));
  return {};
}

/**
 * 二维码状态轮询线程：等待扫描 → 确认 → 完成鉴权
 */
void poll_qr_loop(const std::string &qrsig, const std::stop_token &stop) {
  // ptqrtoken 的 hash33 种子为 0（5381 仅用于 g_tk），实测种子错误会返回 403
  const std::string ptqrtoken = std::to_string(crypto::hash33(qrsig));
  const auto deadline = std::chrono::steady_clock::now() + kQrTimeout;
  const curl::KeyValueList headers = {
    { "referer", kPtLoginReferer },
    { "user-agent", kUserAgent },
  };

  while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
    const std::string action = std::format("0-0-{}", now_millis());
    curl::HttpOptions options;
    options.timeout_seconds = 10; // 轮询请求快速失败，避免单次挂起拖慢状态更新
    options.cookies = { std::format("qrsig={}", qrsig) };
    options.params = {
      { "u1", "https://graph.qq.com/oauth2.0/login_jump" },
      { "ptqrtoken", ptqrtoken },
      { "ptredirect", "0" },
      { "h", "1" },
      { "t", "1" },
      { "g", "1" },
      { "from_ui", "1" },
      { "ptlang", "2052" },
      { "action", action },
      { "js_ver", "20102616" },
      { "js_type", "1" },
      { "pt_uistyle", "40" },
      { "aid", "716027609" },
      { "daid", "383" },
      { "pt_3rd_aid", "100497308" },
      { "has_onekey", "1" },
    };

    // 网络抖动与未知状态码都保持轮询，由超时兜底
    if (auto resp = curl::get_ex("https://ssl.ptlogin2.qq.com/ptqrlogin", headers, options)) {
      if (const auto callback = parse_qr_callback(resp->body)) {
        switch (callback->code) {
          case 66: // 实测 66 = 二维码未失效（等待扫描）
            update_session([](QrSession &session) {
              session.state = QrState::Waiting;
              session.message = "等待扫描";
            });
            break;
          case 67:
            update_session([](QrSession &session) {
              session.state = QrState::Scanned;
              session.message = "已扫描，请在手机上确认";
            });
            break;
          case 65:
            update_session([](QrSession &session) {
              session.state = QrState::Expired;
              session.message = "二维码已过期";
            });
            return;
          case 68:
            update_session([](QrSession &session) {
              session.state = QrState::Refused;
              session.message = "已拒绝登录";
            });
            return;
          case 0:
          case 405: {
            const auto uin = extract_query_param(callback->redirect, "uin");
            const auto sigx = extract_query_param(callback->redirect, "ptsigx");
            if (uin.empty() || sigx.empty()) {
              update_session([](QrSession &session) {
                session.state = QrState::Failed;
                session.message = "登录响应缺少跳转参数";
              });
              return;
            }

            if (const auto done = complete_qr_login(uin, sigx)) {
              update_session([&](QrSession &session) {
                session.state = QrState::Done;
                session.message = "登录成功";
                session.has_credential = true;
                session.cookie = qqmusic_session->cookie();
                session.qq = qqmusic_session->qq();
              });
            } else {
              const auto message = done.error();
              update_session([&](QrSession &session) {
                session.state = QrState::Failed;
                session.message = message;
              });
            }
            return;
          }
          default: break; // 等待扫描等未列出的状态，继续轮询
        }
      }
    }

    if (!sleep_interruptible(kQrPollInterval, stop)) {
      return;
    }
  }

  if (!stop.stop_requested()) {
    update_session([](QrSession &session) {
      session.state = QrState::Expired;
      session.message = "二维码已过期";
    });
  }
}

} // namespace qqmusic_api::auth::detail

namespace qqmusic_api::auth::detail {

/**
 * 发起扫码登录：获取 QQ 登录二维码并启动内部轮询线程
 * 每次状态变化都会调用 on_update（在轮询线程触发，UI 需自行切换到主线程）
 * 无需已有登录态；重复调用会取消上一次登录
 * @param on_update 状态变化回调，Done 时携带完整凭证（cookie 已同步到 qqmusic_session）
 * @return PNG 二维码字节，失败时 success=false 且 message 说明原因
 */
LoginResult login(QrStatusCallback on_update) {
  cancel_impl();

  {
    std::lock_guard lock(g_session_mutex);
    g_session = {};
    g_on_update = std::move(on_update);
  }

  const std::string t = random_fraction();
  curl::HttpOptions options;
  options.follow_redirects = false;
  options.params = {
    { "appid", "716027609" },
    { "e", "2" },
    { "l", "M" },
    { "s", "3" },
    { "d", "72" },
    { "v", "4" },
    { "t", t },
    { "daid", "383" },
    { "pt_3rd_aid", "100497308" },
  };
  const curl::KeyValueList headers = {
    { "referer", kPtLoginReferer },
    { "user-agent", kUserAgent },
  };

  auto resp = curl::get_ex("https://ssl.ptlogin2.qq.com/ptqrshow", headers, options);
  if (!resp) {
    return { false, {}, "获取二维码失败：网络错误" };
  }
  if (resp->body.size() < 8 || resp->body.compare(0, 4, "\x89PNG") != 0) {
    return { false, {}, "获取二维码失败：响应不是 PNG" };
  }
  const auto qrsig = cookie_pair_value(resp->set_cookies, "qrsig");
  if (qrsig.empty()) {
    return { false, {}, "获取二维码失败：缺少 qrsig" };
  }

  g_poll_thread.emplace([qrsig](const std::stop_token &stop) { poll_qr_loop(qrsig, stop); });

  return {
    true,
    std::vector<std::uint8_t>(resp->body.begin(), resp->body.end()),
    {},
  };
}

/**
 * 停止轮询并等待线程退出（关闭登录界面时调用）
 */
void cancel() {
  cancel_impl();
}

/**
 * 凭证续期：优先用 psrf_* 完整字段刷新，失败则降级为 musickey 续期
 * 成功后新 cookie 已同步到 qqmusic_session
 */
RefreshResult refresh() {
  using detail::build_credential_cookie;
  using detail::json_escape;
  using detail::login_error_message;
  using detail::post_login_cgi;

  if (!qqmusic_session->has_login()) {
    return {
      false,
      -1,
      "未登录",
      {},
    };
  }

  auto musickey = qqmusic_session->get_cookie_value("qm_keyst");
  if (musickey.empty()) {
    musickey = qqmusic_session->get_cookie_value("qqmusic_key");
  }

  const auto openid = qqmusic_session->get_cookie_value("psrf_qqopenid");
  const auto refresh_token = qqmusic_session->get_cookie_value("psrf_qqrefresh_token");
  const auto access_token = qqmusic_session->get_cookie_value("psrf_qqaccess_token");
  const auto unionid = qqmusic_session->get_cookie_value("psrf_qqunionid");
  const auto expired_at = qqmusic_session->get_cookie_value("psrf_access_token_expiresAt");
  const auto login_type_text = qqmusic_session->get_cookie_value("login_type");

  int login_type = 1;
  if (!login_type_text.empty()) {
    try {
      login_type = std::stoi(login_type_text);
    } catch (...) {
      login_type = 1;
    }
  }

  const auto parse_number = [](const std::string &text) -> std::int64_t {
    try {
      return std::stoll(text);
    } catch (...) {
      return 0;
    }
  };

  std::string path_a_error;
  int path_a_code = -1;

  // 路径 A：完整凭证刷新（需要 openid + refresh_token + musickey）
  if (!openid.empty() && !refresh_token.empty() && !musickey.empty()) {
    std::string param;
    if (login_type == 1) {
      param = std::format(
        R"({{"openid":"{}","refresh_token":"{}","str_musicid":"{}","musickey":"{}","unionid":"{}","refresh_key":"","loginMode":2}})",
        json_escape(openid),
        json_escape(refresh_token),
        json_escape(qqmusic_session->qq()),
        json_escape(musickey),
        json_escape(unionid)
      );
    } else if (login_type == 2) {
      param = std::format(
        R"({{"openid":"{}","access_token":"{}","refresh_token":"{}","expired_in":{},"musicid":{},"musickey":"{}","refresh_key":"","loginMode":2}})",
        json_escape(openid),
        json_escape(access_token),
        json_escape(refresh_token),
        parse_number(expired_at),
        parse_number(qqmusic_session->qq()),
        json_escape(musickey)
      );
    } else {
      param = std::format(
        R"({{"openid":"{}","access_token":"{}","refresh_token":"{}","expired_in":{},"str_musicid":"{}","musicid":{},"musickey":"{}","unionid":"{}","refresh_key":"","loginMode":2}})",
        json_escape(openid),
        json_escape(access_token),
        json_escape(refresh_token),
        parse_number(expired_at),
        json_escape(qqmusic_session->qq()),
        parse_number(qqmusic_session->qq()),
        json_escape(musickey),
        json_escape(unionid)
      );
    }

    const std::string payload = std::format(
      R"({{"comm":{{"ct":24,"cv":0,"tmeLoginType":{}}},"req_1":{{"module":"music.login.LoginServer","method":"Login","param":{}}}}})",
      login_type,
      param
    );

    if (auto resp = post_login_cgi(payload)) {
      if (resp->code == 0 && !resp->req_1.data.musickey.empty()) {
        const auto new_cookie = build_credential_cookie(qqmusic_session->cookie(), resp->req_1.data);
        qqmusic_session->set_cookie(new_cookie);
        return { true, 0, "刷新成功", new_cookie, json_int(resp->req_1.data.keyExpiresIn) };
      }
      path_a_code = resp->code;
      path_a_error = login_error_message(resp->code);
    } else {
      path_a_error = resp.error();
    }
  }

  // 路径 B：musickey 续期兜底（jsososo 同款）
  if (!musickey.empty()) {
    const std::string payload = std::format(
      R"({{"req_1":{{"module":"QQConnectLogin.LoginServer","method":"QQLogin","param":{{"musicid":"{}","musickey":"{}","expired_in":7776000}}}}}})",
      json_escape(qqmusic_session->qq()),
      json_escape(musickey)
    );

    if (auto resp = post_login_cgi(payload)) {
      if (resp->code == 0 && !resp->req_1.data.musickey.empty()) {
        const auto new_cookie = build_credential_cookie(qqmusic_session->cookie(), resp->req_1.data);
        qqmusic_session->set_cookie(new_cookie);
        const auto expires_in = json_int(resp->req_1.data.keyExpiresIn);
        if (path_a_error.empty()) {
          return { true, 0, "刷新成功", new_cookie, expires_in };
        }
        return { true, 0, "续期成功（完整刷新失败，已降级）", new_cookie, expires_in };
      }
      const auto message =
        path_a_error.empty() ?
          login_error_message(resp->code) :
          std::format(
            "完整刷新失败：{}；续期失败：{}", path_a_error, login_error_message(resp->code)
          );
      return { false, resp->code, message, {} };
    }

    const auto message = path_a_error.empty() ?
                           std::string("网络请求失败") :
                           std::format("完整刷新失败：{}；续期网络请求失败", path_a_error);
    return { false, path_a_code, message, {} };
  }

  return {
    false,
    path_a_code,
    path_a_error.empty() ? std::string("缺少可刷新的凭证字段") : path_a_error,
    {},
  };
}

/** 服务端登录态校验响应，glaze 反射要求结构体位于命名空间作用域。 */
struct ProfileResp {
  int code {};
  int subcode {};
};

/**
 * 服务端校验登录态
 * @return true 表示已过期或未登录；网络异常时视为未过期
 */
bool check_expired() {
  if (qqmusic_session->cookie().empty() || qqmusic_session->qq().empty()) {
    return true;
  }

  auto musickey = qqmusic_session->get_cookie_value("qm_keyst");
  if (musickey.empty()) {
    musickey = qqmusic_session->get_cookie_value("qqmusic_key");
  }
  if (musickey.empty()) {
    return true;
  }

  const std::string g_tk = std::to_string(crypto::hash33(musickey, 5381));
  const std::string &qq = qqmusic_session->qq();
  const std::string &cookie = qqmusic_session->cookie();
  curl::HttpOptions options;
  options.params = {
    { "g_tk", g_tk },   { "format", "json" },   { "inCharset", "utf-8" }, { "outCharset", "utf-8" },
    { "notice", "0" },  { "cid", "205360838" }, { "needNewCode", "0" },   { "loginUin", qq },
    { "hostUin", "0" }, { "userid", qq },       { "reqfrom", "1" },
  };
  const curl::KeyValueList headers = {
    { "cookie", cookie },
    { "referer", kProfileReferer },
    { "user-agent", kUserAgent },
  };

  const auto resp =
    curl::get_ex("https://c6.y.qq.com/rsc/fcgi-bin/fcg_get_profile_homepage.fcg", headers, options);
  if (!resp) {
    return false; // 网络异常无法判定，按未过期处理
  }

  const auto [code, subcode] = read_json<ProfileResp>(resp->body);
  return !(code == 0 && subcode == 0);
}

} // namespace qqmusic_api::auth::detail
