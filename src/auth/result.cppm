/*
 * @Description: 认证 API 返回值结构体
 */
module;
export module qq_music_api:auth_result;

import std;

export namespace qqmusic_api::auth {

/**
 * 扫码登录状态
 */
enum class QrState {
  Waiting,   // 等待扫描
  Scanned,   // 已扫描，待确认
  Confirmed, // 已确认，登录中
  Done,      // 登录成功
  Expired,   // 二维码已过期
  Refused,   // 用户拒绝登录
  Cancelled, // 主动取消
  Failed,    // 流程失败（网络/服务端错误）
};

/**
 * 登录结果：二维码 PNG 字节 + 启动情况
 */
struct LoginResult {
  bool success{};                  // 是否成功启动登录
  std::string image;               // 二维码 PNG 原始字节
  std::string message;             // 失败原因
  std::string qrsig;               // 仅用于本次轮询的二维码签名
};

/**
 * 扫码状态快照：状态变化时通过回调传给调用方
 */
struct QrStatus {
  QrState state{QrState::Waiting}; // 当前状态
  std::string message;             // 状态描述/失败原因
  bool has_credential{};           // state==Done 时凭证是否有效
  std::string cookie;              // 登录成功的完整 cookie（由调用方应用）
  std::string qq;                  // 登录成功的 qq 号
};

/**
 * 状态变化回调：在网络事件循环中触发，UI 需自行切换到主线程
 */
using QrStatusCallback = std::function<void(const QrStatus &)>;

/**
 * 凭证续期结果
 */
struct RefreshResult {
  bool success{};           // 是否刷新成功
  int code{};               // 服务端 code（0 成功）
  std::string message;      // 结果描述/错误信息
  std::string cookie;       // 刷新后的完整 cookie（由调用方应用）
  std::int64_t expires_in{}; // 刷新后 musickey 剩余有效秒数（服务端下发）
};

} // namespace qqmusic_api::auth
