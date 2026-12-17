# qq-music-api

使用 C++23 和 curl 实现的 QQ 音乐 API 封装库（静态库），依赖 libcurl 进行 HTTP 请求，签名/加解密为纯 C++ 实现，不需要 Node.js。

## 快速开始

### 构建依赖

- CMake >= 3.29 + Ninja
- C++23 编译器（MSVC / GCC >= 15 / Clang >= 19）
- libcurl >= 7.68、[glaze](https://github.com/stephenberry/glaze)

### 构建

```bash
mkdir -p build && cd build
cmake .. -G Ninja
cmake --build .
```

### CMake 集成

```cmake
add_subdirectory(libs/qq-music-api)
target_link_libraries(${PROJECT_NAME} qq_music_api)
```

签名和加解密都编译在库里，运行时不需要额外文件。`qq_music_api_copy_scripts` 已废弃为空实现，工程里的调用可以直接删掉。

## 异步请求

所有联网函数都返回可移动的 `qqmusic_api::Async<T>`。URL 拼接、歌词解析和本地会话查询仍直接返回结果。
每个操作在首次 `co_await` 或 `.start()` 时启动，只能消费一次。直接等待无需创建 future。

```cpp
import std;
import qq_music_api;

qqmusic_api::Async<std::size_t> cover_size(std::string mid) {
  auto bytes = co_await qqmusic_api::album::get_album_cover(150, mid);
  co_return bytes.size();
}

int main() {
  auto size = cover_size("003DFRzD192KKD").start();
  std::println("{}", size.get());
}
```

库内的 libcurl multi 事件循环复用连接，最多同时传输 12 个请求，内存响应上限 8 MiB，
传输超时 30 秒。封面请求在建连前预留 16 毫秒供快速滚动时取消。
歌曲下载直接写入目标目录下的临时文件，不受内存响应上限限制。下载完成后才替换目标文件。
图片请求失败时返回空串。调用方可用 `try/catch` 接收歌单请求的异常。
协程等待时将挂起帧的所有权交给请求。默认在完成线程恢复，请勿在该线程阻塞等待其他请求。
调用方的 promise 可实现 `stop_requested()` 取消整条等待链，或实现
`schedule_resume(handle)` 接管恢复调度。两者均需保证不抛异常。

## 使用方式

```cpp
import std;
import qq_music_api;

qqmusic_api::Async<std::size_t> load_songs() {
  const auto list = co_await qqmusic_api::playlist::get_user_playlists();
  if (list.data.disslist.empty()) co_return 0;
  const auto tid = list.data.disslist.front().tid;
  auto page = co_await qqmusic_api::playlist::get_user_playlists_detail(tid, 0, 20);
  co_return page.req_1.data.songlist.size();
}

int main() {
  qqmusic_session->login_from_file();
  std::println("{}", load_songs().start().get());
}
```

### 登录与续期

`auth::login(stop)` 获取二维码。展示 `image` 中的 PNG 后将 `qrsig` 交给
`auth::wait_for_login`。每轮登录使用独立的 `std::stop_source`，关闭面板时调用
`request_stop()`。轮询间隔由网络事件循环调度。中间状态回调在完成线程触发。

```cpp
namespace auth = qqmusic_api::auth;

qqmusic_api::Async<bool> sign_in(std::stop_token stop) {
  auto qr = co_await auth::login(stop);
  if (!qr.success || stop.stop_requested()) co_return false;
  // 在此处展示 qr.image 中的 PNG 数据。
  auto status = co_await auth::wait_for_login(std::move(qr.qrsig), {}, stop);
  if (stop.stop_requested() || status.state != auth::QrState::Done) co_return false;
  qqmusic_session->set_cookie(status.cookie);
  co_return true;
}
```

扫码成功和续期成功都会返回新 Cookie。调用方确认请求仍然有效后，用
`qqmusic_session->set_cookie(...)` 应用凭证并自行持久化。

## API 列表

### 命名空间 `qqmusic_api::auth`

| 函数 | 说明 |
|------|------|
| `login(stop)` | 返回二维码及签名 |
| `wait_for_login(qrsig, on_update, stop)` | 等待扫码和授权，返回最终状态及凭证，取消返回 `Cancelled` |
| `refresh()` | 优先刷新完整凭证，失败后尝试 musickey 续期 |
| `check_expired()` | 检查服务端登录态，网络异常时按未过期处理 |

### 命名空间 `qqmusic_api::album`

| 函数 | 说明 |
|------|------|
| `get_album_cover_url(size, mid)` | 构造专辑封面地址，无网络请求 |
| `get_album_cover(size, mid)` | 获取封面图片字节 |

### 命名空间 `qqmusic_api::user`

| 函数 | 说明 |
|------|------|
| `get_avatar(url)` | 获取头像图片字节 |
| `get_user_info()` | 获取当前登录用户信息（需 cookie） |

### 命名空间 `qqmusic_api::playlist`

| 函数 | 说明 |
|------|------|
| `get_user_playlists(size = 11)` | 获取用户收藏的歌单列表 |
| `get_user_playlists_detail(tid, begin = 0, size = 20)` | 获取歌单详情（含歌曲列表） |
| `add_song_to_playlist(dir_id, song_id)` | 将歌曲添加到歌单（需 QQ + cookie） |
| `delete_song_from_playlist(dir_id, song_id)` | 从歌单移除歌曲（需 QQ + cookie） |

### 命名空间 `qqmusic_api::song`

| 函数 | 说明 |
|------|------|
| `get_song_info(mid)` | 按 mid 查询歌曲详情，返回 `std::optional<SonglistType>`（无需登录） |
| `get_song_download_url(mid, format = m4a_format)` | 获取歌曲下载链接（需 QQ + cookie） |
| `download_song_file(url, path)` | 流式下载文件，成功时返回 true |
| `get_song_lyrics(mid)` | 获取解码后的 LRC 歌词原文（无需登录，无歌词或请求失败时返回空字符串） |
| `parse_lrc(lrc)` | 解析 LRC 原文，兼容 `[mm:ss.xx]` 与 `[mm:ss:xx]` 时间标签，展开重复时间标签并按时间排序，返回 `LrcLine` 列表（原文不是合法 UTF-8 或含 NUL 时为空） |
| `line_at(lines, position_ms)` | 查询播放时间（毫秒）对应的歌词行，尚未开始时返回空 |

### 命名空间 `qqmusic_api::radio`

| 函数 | 说明 |
|------|------|
| `get_guess_you_like(first_play = true, num = 9)` | 获取雷达「猜你喜欢」的推荐歌曲（需 QQ + cookie），返回 `RadioGuessYouLikeResult`。歌曲在 `req_1.data.tracks`，推荐理由在 `req_1.data.extras`，两者下标对应；每次调用结果不同，单次返回数量由服务端决定（实测 3~5 首）。未登录时 `req_1.code` 为 1000，响应解析失败时为 -1 |
| `get_daily_recommend()` | 获取当前账号的「每日30首」（需 QQ + cookie），返回 `DailyRecommendResult`。`code == 0` 时可读取 `playlist_id` 和 `songs`；未取得歌曲时为 `-1` 或服务端错误码。缺少 QQ 号、cookie 或传输失败时会抛出异常 |

### 支持的音频格式

| 常量 | 格式 |
|------|------|
| `m4a_format` | M4A（默认） |
| `mp3_128_format` | MP3 128kbps |
| `mp3_320_format` | MP3 320kbps |
| `ape_format` | APE 无损 |
| `flac_format` | FLAC 无损 |

### 认证会话

导入 `qq_music_api` 后可使用全局认证会话 `qqmusic_session`，其类型为 `AuthSession *`。

| 成员 | 说明 |
|------|------|
| `qqmusic_session->qq()` | 用户 QQ 号（只读，由 cookie 解析） |
| `qqmusic_session->cookie()` | 用户 cookie（只读） |
| `qqmusic_session->get_cookie_value(name)` | 读取指定 Cookie 字段，找不到时返回空字符串 |
| `qqmusic_session->has_login()` | 是否已登录 |
| `qqmusic_session->expires_in()` | musickey 剩余有效秒数（实时计算）：`>0` 剩余，`0` 字段缺失（旧 cookie，续期一次后可用），`<0` 已过期 |
| `qqmusic_session->set_cookie(content)` | 回填完整 Cookie 头，解析 QQ 号并刷新登录状态 |
| `qqmusic_session->login_from_file(path = "cookie.txt")` | 从文件读取 cookie |
