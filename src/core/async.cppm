export module qq_music_api:async;

import std;

namespace qqmusic_api::detail {

/** 独占挂起的调用者。嵌套请求逐层查询取消状态，移交后不再访问原帧。 */
class Continuation {
public:
  template <typename Promise>
  explicit Continuation(std::coroutine_handle<Promise> handle) noexcept : handle_(handle) {
    if constexpr (requires { handle.promise().stop_requested(); }) {
      stopped_ = [](std::coroutine_handle<> frame) noexcept {
        return std::coroutine_handle<Promise>::from_address(frame.address())
          .promise()
          .stop_requested();
      };
    }
    if constexpr (requires { handle.promise().schedule_resume(handle); }) {
      schedule_ = [](std::coroutine_handle<> frame) noexcept {
        auto caller = std::coroutine_handle<Promise>::from_address(frame.address());
        caller.promise().schedule_resume(caller);
      };
    }
  }

  Continuation(Continuation &&other) noexcept :
    handle_(std::exchange(other.handle_, {})), stopped_(other.stopped_),
    schedule_(other.schedule_) {
  }

  ~Continuation() {
    if (handle_) handle_.destroy();
  }

  /** 被取消的请求随所有者析构，禁止在原调用者上继续执行。 */
  bool expired() const noexcept {
    return !handle_ || (stopped_ && stopped_(handle_));
  }

  /** 有调度器时交还调度器，否则在完成请求的线程恢复。 */
  void resume() && noexcept {
    if (expired()) return;
    auto caller = std::exchange(handle_, {});
    if (schedule_)
      schedule_(caller);
    else
      caller.resume();
  }

private:
  std::coroutine_handle<> handle_;
  bool (*stopped_)(std::coroutine_handle<>) noexcept = nullptr;
  void (*schedule_)(std::coroutine_handle<>) noexcept = nullptr;
};

} // namespace qqmusic_api::detail

export namespace qqmusic_api {

/**
 * 单次消费的异步操作。co_await 直接把结果写入调用者帧，
 * 仅显式调用 start() 时才创建 future。启动后由当前挂起点独占整个调用链。
 */
template <typename T>
class [[nodiscard]] Async {
public:
  struct promise_type;
  using Handle = std::coroutine_handle<promise_type>;

  explicit Async(Handle handle) noexcept : handle_(handle) {
  }

  Async(Async &&other) noexcept : handle_(std::exchange(other.handle_, {})) {
  }

  ~Async() {
    if (handle_) handle_.destroy();
  }

  /** 非协程调用者可一次启动多个请求，再分别取回结果。 */
  std::future<T> start() && {
    if (!handle_) throw std::logic_error("异步操作只能启动一次");
    auto result = handle_.promise().output.emplace().get_future();
    std::exchange(handle_, {}).resume();
    return result;
  }

  bool await_ready() const {
    if (!handle_) throw std::logic_error("异步操作只能启动一次");
    return false;
  }

  template <typename Promise>
  std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> caller) noexcept {
    auto &promise = handle_.promise();
    promise.receiver = this;
    promise.parent.emplace(caller);
    return std::exchange(handle_, {});
  }

  T await_resume() {
    if (error_) std::rethrow_exception(error_);
    return std::move(*value_);
  }

  struct promise_type {
    std::optional<detail::Continuation> parent; // 等待结果的上层协程
    Async *receiver = nullptr;                  // 挂起后地址稳定，由 parent 保活
    std::optional<std::promise<T>> output;      // 仅供 start() 使用

    Async get_return_object() noexcept {
      return Async(Handle::from_promise(*this));
    }

    std::suspend_always initial_suspend() const noexcept {
      return {};
    }

    std::suspend_never final_suspend() noexcept {
      if (parent) std::move(*parent).resume();
      return {};
    }

    bool stop_requested() const noexcept {
      return parent && parent->expired();
    }

    void return_value(T value) {
      if (receiver)
        receiver->value_.emplace(std::move(value));
      else
        output->set_value(std::move(value));
    }

    void unhandled_exception() noexcept {
      if (receiver)
        receiver->error_ = std::current_exception();
      else
        output->set_exception(std::current_exception());
    }
  };

private:
  Handle handle_;
  std::optional<T> value_;
  std::exception_ptr error_;
};

} // namespace qqmusic_api
