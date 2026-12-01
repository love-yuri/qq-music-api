/*
 * @Description: QQ 音乐接口签名/加解密（纯 C++ 实现，对应网页端的 _getSecuritySign / __cgiEncrypt / __cgiDecrypt）
 */
module;
export module qq_music_api:crypto;

import std;

// ======================== JSON 规范化 ========================

/**
 * 按 JS Number.prototype.toString() 的规则格式化有限浮点数
 * @param value 待格式化的数
 * @return 十进制字符串
 */
std::string js_number_to_string(const double value) {
  if (value == 0) {
    return "0";
  }
  // 最短往返的科学计数表示 d.ddd e±XX
  char buffer[64]{};
  const auto result = std::to_chars(buffer, buffer + std::size(buffer), std::abs(value), std::chars_format::scientific);
  const std::string_view repr(buffer, result.ptr - buffer);
  const auto e_pos = repr.find('e');
  std::string digits;
  for (const char ch : repr.substr(0, e_pos)) {
    if (ch != '.') {
      digits.push_back(ch);
    }
  }
  const int k = static_cast<int>(digits.size());                    // 有效数字个数
  const int n = std::stoi(std::string(repr.substr(e_pos + 1))) + 1; // 小数点位置: 0.d1..dk × 10^n
  const int exp10 = n - 1;
  std::string out = value < 0 ? "-" : "";
  if (k <= n && n <= 21) {
    out += digits + std::string(n - k, '0');
  } else if (0 < n && n <= 21) {
    out += digits.substr(0, n) + "." + digits.substr(n);
  } else if (-6 < n && n <= 0) {
    out += "0." + std::string(-n, '0') + digits;
  } else {
    out += (k == 1 ? digits : digits.substr(0, 1) + "." + digits.substr(1)) + "e" + (exp10 >= 0 ? "+" : "-") + std::to_string(std::abs(exp10));
  }
  return out;
}

/**
 * 对象键的输出顺序：数组下标形式的键按数值升序排在前面，其余键排在最后
 * @param key 规范化后的键（含引号）
 * @return 排序用的序号
 */
std::uint64_t array_order(const std::string_view key) {
  const std::string_view text = key.substr(1, key.size() - 2);
  // 数组下标是 0 到 2^32-2 的整数的规范十进制写法（没有前导零、符号）
  if (text.empty() || text.size() > 10 || (text.size() > 1 && text.front() == '0')) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  std::uint64_t value = 0;
  for (const char ch : text) {
    if (ch < '0' || ch > '9') {
      return std::numeric_limits<std::uint64_t>::max();
    }
    value = value * 10 + static_cast<unsigned>(ch - '0');
  }
  return value < 4294967295ull ? value : std::numeric_limits<std::uint64_t>::max();
}

/**
 * JSON 规范化，等价于 JS 的 JSON.stringify(JSON.parse(text))：
 * 去掉空白、按 JS 规则重新转义字符串和格式化数字、合并同名键并调整键的顺序
 */
class JsonMinifier final {
  std::string_view text_; // 输入
  std::size_t pos_ = 0;   // 当前位置
  std::string out_;       // 输出

  explicit JsonMinifier(const std::string_view text) : text_(text) {
  }

  /**
   * 抛出格式错误
   * @param reason 错误原因
   */
  [[noreturn]] void fail(const std::string_view reason) const {
    throw std::runtime_error(std::format("json 格式错误: {}, 位置 {}", reason, pos_));
  }

  /**
   * @return 当前字符，已到末尾时抛出格式错误
   */
  [[nodiscard]] char peek() const {
    if (pos_ >= text_.size()) {
      fail("内容不完整");
    }
    return text_[pos_];
  }

  /**
   * 跳过空白字符
   */
  void skip_ws() {
    while (pos_ < text_.size()) {
      const char ch = text_[pos_];
      if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r') {
        break;
      }
      ++pos_;
    }
  }

  /**
   * 消费指定字符，不匹配时抛出格式错误
   * @param ch 期望的字符
   */
  void expect(const char ch) {
    if (peek() != ch) {
      fail(std::format("期望 '{}'", ch));
    }
    ++pos_;
  }

  /**
   * 追加一个码点的 UTF-8 编码
   * @param code_point 码点
   */
  void append_utf8(const unsigned int code_point) {
    if (code_point < 0x80) {
      out_ += static_cast<char>(code_point);
    } else if (code_point < 0x800) {
      out_ += static_cast<char>(0xc0 | (code_point >> 6));
      out_ += static_cast<char>(0x80 | (code_point & 0x3f));
    } else if (code_point < 0x10000) {
      out_ += static_cast<char>(0xe0 | (code_point >> 12));
      out_ += static_cast<char>(0x80 | ((code_point >> 6) & 0x3f));
      out_ += static_cast<char>(0x80 | (code_point & 0x3f));
    } else {
      out_ += static_cast<char>(0xf0 | (code_point >> 18));
      out_ += static_cast<char>(0x80 | ((code_point >> 12) & 0x3f));
      out_ += static_cast<char>(0x80 | ((code_point >> 6) & 0x3f));
      out_ += static_cast<char>(0x80 | (code_point & 0x3f));
    }
  }

  /**
   * 按 JSON.stringify 的规则输出一个码点（控制字符和引号、反斜杠会被转义）
   * @param code_point 码点
   */
  void emit_code_point(const unsigned int code_point) {
    switch (code_point) {
    case '"':
      out_ += "\\\"";
      break;
    case '\\':
      out_ += "\\\\";
      break;
    case '\b':
      out_ += "\\b";
      break;
    case '\t':
      out_ += "\\t";
      break;
    case '\n':
      out_ += "\\n";
      break;
    case '\f':
      out_ += "\\f";
      break;
    case '\r':
      out_ += "\\r";
      break;
    default:
      if (code_point < 0x20) {
        out_ += std::format("\\u{:04x}", code_point);
      } else {
        append_utf8(code_point);
      }
    }
  }

  /**
   * 读取 \u 之后的 4 位十六进制
   * @return 码元
   */
  [[nodiscard]] unsigned int parse_hex4() {
    if (pos_ + 4 > text_.size()) {
      fail("\\u 转义后应为 4 位十六进制");
    }
    unsigned int value = 0;
    for (int i = 0; i < 4; ++i) {
      const char ch = text_[pos_ + i];
      unsigned int digit;
      if (ch >= '0' && ch <= '9') {
        digit = ch - '0';
      } else if (ch >= 'a' && ch <= 'f') {
        digit = ch - 'a' + 10;
      } else if (ch >= 'A' && ch <= 'F') {
        digit = ch - 'A' + 10;
      } else {
        fail("\\u 转义后应为 4 位十六进制");
      }
      value = value * 16 + digit;
    }
    pos_ += 4;
    return value;
  }

  /**
   * 处理 \uXXXX 转义，代理项对会合并成码点
   */
  void parse_unicode_escape() {
    const unsigned int high = parse_hex4();
    // 高代理项后紧跟低代理项时组合成一个码点
    if (high >= 0xd800 && high <= 0xdbff && pos_ + 6 <= text_.size() && text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
      const std::size_t save = pos_;
      pos_ += 2;
      const unsigned int low = parse_hex4();
      if (low >= 0xdc00 && low <= 0xdfff) {
        emit_code_point(0x10000 + ((high - 0xd800) << 10) + (low - 0xdc00));
        return;
      }
      pos_ = save;
    }
    if (high >= 0xd800 && high <= 0xdfff) {
      // 孤立的代理项无法编码成 UTF-8，JSON.stringify 会把它重新转义
      out_ += std::format("\\u{:04x}", high);
    } else {
      emit_code_point(high);
    }
  }

  /**
   * 解析字符串并按 JSON.stringify 的规则重新转义
   */
  void parse_string() {
    expect('"');
    out_ += '"';
    for (;;) {
      const char ch = peek();
      ++pos_;
      if (ch == '"') {
        break;
      }
      if (ch == '\\') {
        const char esc = peek();
        ++pos_;
        switch (esc) {
        case '"':
          out_ += "\\\"";
          break;
        case '\\':
          out_ += "\\\\";
          break;
        case '/':
          out_ += '/';
          break;
        case 'b':
          out_ += "\\b";
          break;
        case 'f':
          out_ += "\\f";
          break;
        case 'n':
          out_ += "\\n";
          break;
        case 'r':
          out_ += "\\r";
          break;
        case 't':
          out_ += "\\t";
          break;
        case 'u':
          parse_unicode_escape();
          break;
        default:
          fail("非法的转义字符");
        }
      } else if (static_cast<unsigned char>(ch) < 0x20) {
        fail("字符串中存在未转义的控制字符");
      } else {
        out_ += ch; // 含 UTF-8 多字节序列，原样保留
      }
    }
    out_ += '"';
  }

  /**
   * 解析数字，按 JS 规则重新格式化
   */
  void parse_number() {
    const std::size_t start = pos_;
    const auto consume_digits = [&] {
      const std::size_t digits_start = pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
        ++pos_;
      }
      if (pos_ == digits_start) {
        fail("数字格式错误");
      }
    };
    if (peek() == '-') {
      ++pos_;
    }
    if (peek() == '0') {
      ++pos_;
    } else if (peek() >= '1' && peek() <= '9') {
      consume_digits();
    } else {
      fail("非法的数字");
    }
    if (pos_ < text_.size() && text_[pos_] == '.') {
      ++pos_;
      consume_digits();
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
        ++pos_;
      }
      consume_digits();
    }
    const std::string_view token = text_.substr(start, pos_ - start);
    double value = 0;
    const auto result = std::from_chars(token.data(), token.data() + token.size(), value);
    if (result.ec == std::errc::result_out_of_range) {
      // 超出范围时退回到 strtod，得到 ±inf 或 0
      const std::string text(token);
      value = std::strtod(text.c_str(), nullptr);
    } else if (result.ec != std::errc{}) {
      fail("非法的数字");
    }
    // 超出双精度范围的数在 JSON.parse 后是 Infinity，JSON.stringify 输出 null
    out_ += std::isfinite(value) ? js_number_to_string(value) : "null";
  }

  /**
   * 解析一个值
   */
  void parse_value() {
    switch (peek()) {
    case '{':
      parse_object();
      break;
    case '[':
      parse_array();
      break;
    case '"':
      parse_string();
      break;
    case 't':
      parse_literal("true");
      break;
    case 'f':
      parse_literal("false");
      break;
    case 'n':
      parse_literal("null");
      break;
    default:
      parse_number();
    }
  }

  /**
   * 解析字面量
   * @param literal true / false / null
   */
  void parse_literal(const std::string_view literal) {
    if (!text_.substr(pos_).starts_with(literal)) {
      fail(std::format("期望 '{}'", literal));
    }
    pos_ += literal.size();
    out_ += literal;
  }

  /**
   * 解析数组
   */
  void parse_array() {
    expect('[');
    out_ += '[';
    skip_ws();
    if (peek() == ']') {
      ++pos_;
    } else {
      for (;;) {
        parse_value();
        skip_ws();
        if (peek() == ',') {
          ++pos_;
          out_ += ',';
          skip_ws();
        } else {
          expect(']');
          break;
        }
      }
    }
    out_ += ']';
  }

  /**
   * 把 parse 的输出收集到单独的字符串里，不混入外层输出
   * @param parse 解析函数
   * @return 解析产生的文本
   */
  template <typename Parse>
  std::string capture(Parse &&parse) {
    std::string outer = std::exchange(out_, {});
    parse();
    return std::exchange(out_, std::move(outer));
  }

  /**
   * 解析对象。JSON.parse 会合并同名键（后者覆盖值，位置沿用首次出现的地方），
   * JSON.stringify 则先输出数组下标形式的键（按数值升序），其余键按首次出现的顺序输出
   */
  void parse_object() {
    struct Entry {
      std::string key;   // 规范化后的键（含引号）
      std::string value; // 规范化后的值
    };
    std::vector<Entry> entries;

    expect('{');
    skip_ws();
    if (peek() == '}') {
      ++pos_;
    } else {
      std::unordered_map<std::string, std::size_t> positions;
      for (;;) {
        Entry entry{capture([&] { parse_string(); }), {}};
        skip_ws();
        expect(':');
        skip_ws();
        entry.value = capture([&] { parse_value(); });
        if (const auto found = positions.find(entry.key); found != positions.end()) {
          entries[found->second].value = std::move(entry.value);
        } else {
          positions.emplace(entry.key, entries.size());
          entries.push_back(std::move(entry));
        }
        skip_ws();
        if (peek() == ',') {
          ++pos_;
          skip_ws();
        } else {
          expect('}');
          break;
        }
      }
    }
    std::ranges::stable_sort(entries, [](const Entry &a, const Entry &b) { return array_order(a.key) < array_order(b.key); });

    out_ += '{';
    for (std::size_t i = 0; i < entries.size(); ++i) {
      if (i > 0) {
        out_ += ',';
      }
      out_ += entries[i].key;
      out_ += ':';
      out_ += entries[i].value;
    }
    out_ += '}';
  }

public:
  /**
   * 规范化 JSON 文本
   * @param text JSON 文本
   * @return 规范化后的 JSON 文本
   * @throws std::runtime_error JSON 格式错误
   */
  static std::string normalize(const std::string_view text) {
    JsonMinifier minifier{text};
    minifier.skip_ws();
    minifier.parse_value();
    minifier.skip_ws();
    if (minifier.pos_ != text.size()) {
      minifier.fail("末尾存在多余内容");
    }
    return std::move(minifier.out_);
  }
};

// ======================== SHA-1 ========================

/**
 * 计算 SHA-1 摘要
 * @param data 输入数据
 * @return 20 字节摘要
 */
std::array<unsigned char, 20> sha1(const std::string_view data) {
  std::array<std::uint32_t, 5> state{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
  const auto left_rotate = [](const std::uint32_t x, const unsigned n) { return (x << n) | (x >> (32 - n)); };
  const auto process = [&](const unsigned char *chunk) {
    std::array<std::uint32_t, 80> w{};
    for (std::size_t i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(chunk[4 * i]) << 24) | (static_cast<std::uint32_t>(chunk[4 * i + 1]) << 16) | (static_cast<std::uint32_t>(chunk[4 * i + 2]) << 8) | chunk[4 * i + 3];
    }
    for (std::size_t i = 16; i < w.size(); ++i) {
      w[i] = left_rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    std::uint32_t a = state[0];
    std::uint32_t b = state[1];
    std::uint32_t c = state[2];
    std::uint32_t d = state[3];
    std::uint32_t e = state[4];
    for (std::size_t i = 0; i < w.size(); ++i) {
      std::uint32_t f;
      std::uint32_t k;
      if (i < 20) {
        f = (b & c) | (~b & d);
        k = 0x5a827999;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ed9eba1;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8f1bbcdc;
      } else {
        f = b ^ c ^ d;
        k = 0xca62c1d6;
      }
      const std::uint32_t temp = left_rotate(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = left_rotate(b, 30);
      b = a;
      a = temp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
  };

  // 末尾填充: 0x80 + 若干 0 + 64 位大端的比特长度，最多占两个分组
  std::array<unsigned char, 128> tail{};
  const std::size_t full_blocks = data.size() / 64;
  const std::size_t rest = data.size() % 64;
  if (!data.empty()) {
    const auto *bytes = reinterpret_cast<const unsigned char *>(data.data());
    for (std::size_t i = 0; i < full_blocks; ++i) {
      process(bytes + 64 * i);
    }
    for (std::size_t i = 0; i < rest; ++i) {
      tail[i] = bytes[64 * full_blocks + i];
    }
  }
  tail[rest] = 0x80;
  const std::size_t tail_blocks = rest + 9 > 64 ? 2 : 1;
  const std::uint64_t bit_len = static_cast<std::uint64_t>(data.size()) * 8;
  for (std::size_t i = 0; i < 8; ++i) {
    tail[64 * tail_blocks - 1 - i] = static_cast<unsigned char>(bit_len >> (8 * i));
  }
  process(tail.data());
  if (tail_blocks == 2) {
    process(tail.data() + 64);
  }

  std::array<unsigned char, 20> digest{};
  for (std::size_t i = 0; i < state.size(); ++i) {
    for (std::size_t j = 0; j < 4; ++j) {
      digest[4 * i + j] = static_cast<unsigned char>(state[i] >> (24 - 8 * j));
    }
  }
  return digest;
}

// ======================== AES-128-GCM ========================

using AesBlock = std::array<unsigned char, 16>;
using AesRoundKeys = std::array<AesBlock, 11>;

/**
 * GF(2^8) 乘法，多项式 x^8 + x^4 + x^3 + x + 1
 * @param a 乘数
 * @param b 被乘数
 * @return 乘积
 */
constexpr unsigned char gf_mul(unsigned char a, unsigned char b) {
  unsigned char product = 0;
  for (int i = 0; i < 8; ++i) {
    if (b & 1) {
      product ^= a;
    }
    b >>= 1;
    const unsigned char high = a & 0x80;
    a = static_cast<unsigned char>(a << 1);
    if (high) {
      a ^= 0x1b;
    }
  }
  return product;
}

/**
 * 生成 AES S 盒：乘法逆元 + 仿射变换，逆元借助以 3 为生成元的对数表求得
 */
constexpr std::array<unsigned char, 256> make_aes_sbox() {
  // exp_table[i] = 3^i, log_table[3^i] = i
  std::array<unsigned char, 255> exp_table{};
  std::array<unsigned char, 256> log_table{};
  unsigned char power = 1;
  for (std::size_t i = 0; i < exp_table.size(); ++i) {
    exp_table[i] = power;
    log_table[power] = static_cast<unsigned char>(i);
    power = gf_mul(power, 3);
  }

  std::array<unsigned char, 256> sbox{};
  for (unsigned int x = 0; x < 256; ++x) {
    // 3^255 = 1, 所以 x = 3^k 的逆元是 3^(255-k)
    const unsigned int inverse = x == 0 ? 0 : exp_table[(255 - log_table[x]) % 255];
    unsigned int rotated = inverse;
    unsigned int value = inverse;
    for (unsigned int rot = 1; rot <= 4; ++rot) {
      rotated = ((rotated << 1) | (rotated >> 7)) & 0xff;
      value ^= rotated;
    }
    sbox[x] = static_cast<unsigned char>(value ^ 0x63);
  }
  return sbox;
}

constexpr std::array<unsigned char, 256> kAesSbox = make_aes_sbox();
static_assert(kAesSbox[0x00] == 0x63 && kAesSbox[0x01] == 0x7c && kAesSbox[0x53] == 0xed && kAesSbox[0xff] == 0x16);

/**
 * AES-128 密钥扩展
 * @param key 16 字节密钥
 * @return 11 组轮密钥
 */
AesRoundKeys aes128_expand_key(const AesBlock &key) {
  AesRoundKeys round_keys{};
  round_keys[0] = key;
  unsigned char rcon = 0x01;
  for (std::size_t i = 1; i < round_keys.size(); ++i) {
    const AesBlock &prev = round_keys[i - 1];
    AesBlock &cur = round_keys[i];
    // 对最后一个字做 RotWord + SubWord，再异或轮常量
    const std::array<unsigned char, 4> temp{
      static_cast<unsigned char>(kAesSbox[prev[13]] ^ rcon),
      kAesSbox[prev[14]],
      kAesSbox[prev[15]],
      kAesSbox[prev[12]],
    };
    rcon = gf_mul(rcon, 2);
    for (std::size_t j = 0; j < 4; ++j) {
      cur[j] = prev[j] ^ temp[j];
    }
    for (std::size_t j = 4; j < cur.size(); ++j) {
      cur[j] = prev[j] ^ cur[j - 4];
    }
  }
  return round_keys;
}

/**
 * AES-128 加密一个分组
 * @param round_keys 轮密钥
 * @param input 16 字节明文
 * @return 16 字节密文
 */
AesBlock aes128_encrypt_block(const AesRoundKeys &round_keys, const AesBlock &input) {
  AesBlock state = input;
  const auto add_round_key = [&](const AesBlock &round_key) {
    for (std::size_t i = 0; i < state.size(); ++i) {
      state[i] ^= round_key[i];
    }
  };
  const auto sub_bytes_shift_rows = [&] {
    AesBlock next{};
    for (std::size_t col = 0; col < 4; ++col) {
      for (std::size_t row = 0; row < 4; ++row) {
        // 第 row 行循环左移 row 个字节
        next[4 * col + row] = kAesSbox[state[4 * ((col + row) % 4) + row]];
      }
    }
    state = next;
  };
  const auto mix_columns = [&] {
    AesBlock next{};
    for (std::size_t col = 0; col < 4; ++col) {
      const unsigned char *column = state.data() + 4 * col;
      for (std::size_t row = 0; row < 4; ++row) {
        next[4 * col + row] = gf_mul(column[row], 2) ^ gf_mul(column[(row + 1) % 4], 3) ^ column[(row + 2) % 4] ^ column[(row + 3) % 4];
      }
    }
    state = next;
  };

  add_round_key(round_keys[0]);
  for (std::size_t round = 1; round < round_keys.size() - 1; ++round) {
    sub_bytes_shift_rows();
    mix_columns();
    add_round_key(round_keys[round]);
  }
  sub_bytes_shift_rows();
  add_round_key(round_keys.back());
  return state;
}

/**
 * GF(2^128) 上的乘法，采用 GCM 的位序约定（字节串首位是最高位）
 * @param a 乘数
 * @param b 被乘数
 * @return 乘积
 */
AesBlock ghash_mul(const AesBlock &a, const AesBlock &b) {
  AesBlock product{};
  AesBlock v = b;
  for (std::size_t i = 0; i < 128; ++i) {
    if ((a[i / 8] >> (7 - i % 8)) & 1) {
      for (std::size_t j = 0; j < product.size(); ++j) {
        product[j] ^= v[j];
      }
    }
    const unsigned char lowest = v[15] & 1;
    for (std::size_t j = product.size() - 1; j > 0; --j) {
      v[j] = static_cast<unsigned char>((v[j] >> 1) | (v[j - 1] << 7));
    }
    v[0] >>= 1;
    if (lowest) {
      v[0] ^= 0xe1;
    }
  }
  return product;
}

/**
 * AES-128-GCM 加密，无附加数据，认证标签为 16 字节
 * @param key 16 字节密钥
 * @param iv 12 字节初始向量
 * @param plaintext 明文
 * @return 密文 + 认证标签
 */
std::string aes128_gcm_encrypt(const AesBlock &key, const std::string_view iv, const std::string_view plaintext) {
  const AesRoundKeys round_keys = aes128_expand_key(key);
  const AesBlock hash_key = aes128_encrypt_block(round_keys, AesBlock{});

  // 初始计数块: IV + 0x00000001，之后的分组从 2 开始计数
  AesBlock counter{};
  for (std::size_t i = 0; i < iv.size(); ++i) {
    counter[i] = static_cast<unsigned char>(iv[i]);
  }
  counter[15] = 1;
  const AesBlock tag_mask = aes128_encrypt_block(round_keys, counter);

  std::string ciphertext(plaintext.size(), '\0');
  AesBlock tag{};
  for (std::size_t offset = 0; offset < plaintext.size(); offset += 16) {
    for (std::size_t i = counter.size(); i-- > counter.size() - 4;) {
      if (++counter[i] != 0) {
        break;
      }
    }
    const AesBlock keystream = aes128_encrypt_block(round_keys, counter);
    // 密文分组，不足 16 字节时补 0
    AesBlock block{};
    const std::size_t count = std::min<std::size_t>(16, plaintext.size() - offset);
    for (std::size_t i = 0; i < count; ++i) {
      block[i] = static_cast<unsigned char>(plaintext[offset + i]) ^ keystream[i];
      ciphertext[offset + i] = static_cast<char>(block[i]);
    }
    for (std::size_t i = 0; i < tag.size(); ++i) {
      tag[i] ^= block[i];
    }
    tag = ghash_mul(tag, hash_key);
  }
  // 末块: 附加数据长度 (0) + 密文长度，均为 64 位大端的比特数
  const std::uint64_t bit_len = static_cast<std::uint64_t>(plaintext.size()) * 8;
  for (std::size_t i = 0; i < 8; ++i) {
    tag[15 - i] ^= static_cast<unsigned char>(bit_len >> (8 * i));
  }
  tag = ghash_mul(tag, hash_key);

  for (std::size_t i = 0; i < tag.size(); ++i) {
    ciphertext += static_cast<char>(tag[i] ^ tag_mask[i]);
  }
  return ciphertext;
}

// ======================== Base64 ========================

constexpr std::string_view kBase64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/**
 * Base64 编码
 * @param data 原始数据
 * @param padding 长度不是 3 的倍数时是否补 '='
 * @return 编码结果
 */
std::string base64_encode(const std::string_view data, const bool padding) {
  std::string out;
  out.reserve((data.size() + 2) / 3 * 4);
  for (std::size_t i = 0; i < data.size(); i += 3) {
    const std::size_t count = std::min<std::size_t>(3, data.size() - i);
    const unsigned b0 = static_cast<unsigned char>(data[i]);
    const unsigned b1 = count > 1 ? static_cast<unsigned char>(data[i + 1]) : 0;
    const unsigned b2 = count > 2 ? static_cast<unsigned char>(data[i + 2]) : 0;
    out += kBase64Alphabet[b0 >> 2];
    out += kBase64Alphabet[((b0 & 3) << 4) | (b1 >> 4)];
    if (count > 1) {
      out += kBase64Alphabet[((b1 & 15) << 2) | (b2 >> 6)];
    } else if (padding) {
      out += '=';
    }
    if (count > 2) {
      out += kBase64Alphabet[b2 & 63];
    } else if (padding) {
      out += '=';
    }
  }
  return out;
}

// ======================== 密钥与常量 ========================

// 签名用：摘要的每个字节与它异或
constexpr std::array<unsigned char, 20> kSignXorKey{
  89,
  39,
  179,
  150,
  218,
  82,
  58,
  252,
  177,
  52,
  186,
  123,
  120,
  64,
  242,
  133,
  143,
  161,
  121,
  179,
};
// 签名开头/结尾取的是摘要十六进制串中这些位置上的字符，40 越界对应 JS 里的 undefined（拼接时为空）
constexpr std::array<std::size_t, 8> kSignHeadIndex{23, 14, 6, 36, 16, 40, 7, 19};
constexpr std::array<std::size_t, 8> kSignTailIndex{16, 1, 32, 12, 19, 27, 8, 5};
// 请求体加密密钥（AES-128）
constexpr AesBlock kEncryptKey{0xbd, 0x30, 0x5f, 0x10, 0xd0, 0xff, 0x74, 0xb6, 0xef, 0x54, 0xda, 0xb8, 0x35, 0xb5, 0xe1, 0xcf};
// 响应解密用：循环异或
constexpr std::array<unsigned char, 21> kDecryptXorKey{
  0x7a,
  0x3f,
  0x8c,
  0x1d,
  0x5e,
  0x9b,
  0x2f,
  0x0a,
  0x6c,
  0x4d,
  0x7e,
  0x8b,
  0x1f,
  0x3a,
  0x5c,
  0x9d,
  0x0e,
  0x2b,
  0x6f,
  0x4a,
  0x81,
};

/**
 * 生成随机初始向量
 * @return 12 字节初始向量
 */
std::array<unsigned char, 12> random_iv() {
  std::random_device device;
  std::array<unsigned char, 12> iv{};
  for (auto &byte : iv) {
    byte = static_cast<unsigned char>(device());
  }
  return iv;
}

/**
 * 提供请求签名与加解密功能
 */
export namespace crypto {

/**
 * QQ 系 hash33 算法（ptqrtoken / g_tk 计算）
 * @param s 待哈希字符串
 * @param h 初始值，g_tk/ptqrtoken 场景传 5381
 * @return 哈希结果（已掩码 0x7FFFFFFF）
 */
unsigned hash33(const std::string_view s, const unsigned h = 0) {
  unsigned hash = h;
  for (const unsigned char ch : s) {
    hash = (hash << 5) + hash + ch;
  }
  return 2147483647U & hash;
}

/**
 * 获取发送需要的 sign
 * @param data 请求数据（JSON 文本）
 * @return sign 参数，即 "zzc" 开头的字符串
 * @throws std::runtime_error JSON 格式错误
 */
std::string get_sign(const std::string_view data) {
  constexpr std::string_view kHexDigits = "0123456789ABCDEF";
  const auto digest = sha1(JsonMinifier::normalize(data));

  std::string hex;
  hex.reserve(digest.size() * 2);
  for (const unsigned char byte : digest) {
    hex += kHexDigits[byte >> 4];
    hex += kHexDigits[byte & 15];
  }

  std::string sign = "zzc";
  for (const std::size_t index : kSignHeadIndex) {
    if (index < hex.size()) {
      sign += hex[index];
    }
  }
  std::array<unsigned char, 20> mixed{};
  for (std::size_t i = 0; i < digest.size(); ++i) {
    mixed[i] = digest[i] ^ kSignXorKey[i];
  }
  // 网页端的实现不补 '='，并去掉了 '/' 和 '+'
  std::string encoded = base64_encode(
    std::string_view(reinterpret_cast<const char *>(mixed.data()), mixed.size()), false);
  std::erase_if(encoded, [](const char ch) { return ch == '/' || ch == '+'; });
  sign += encoded;
  for (const std::size_t index : kSignTailIndex) {
    sign += hex[index];
  }

  for (char &ch : sign) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return sign;
}

/**
 * 获取加密后的 data
 * @param data 请求数据（JSON 文本）
 * @return Base64 文本：初始向量 + AES-128-GCM 密文 + 认证标签
 * @throws std::runtime_error JSON 格式错误
 */
std::string get_encrypt(const std::string_view data) {
  const auto plaintext = JsonMinifier::normalize(data);
  const auto iv = random_iv();
  std::string body(iv.begin(), iv.end());
  body += aes128_gcm_encrypt(
    kEncryptKey,
    std::string_view(reinterpret_cast<const char *>(iv.data()), iv.size()),
    plaintext);
  return base64_encode(body, true);
}

/**
 * 将数据解密
 * @param data 接口返回的原始响应体
 * @return 解密后的响应（UTF-8 文本）
 */
std::string get_decrypt(const std::string_view data) {
  std::string out(data);
  for (std::size_t i = 0; i < out.size(); ++i) {
    out[i] = static_cast<char>(static_cast<unsigned char>(out[i]) ^ kDecryptXorKey[i % kDecryptXorKey.size()]);
  }
  return out;
}

} // namespace crypto
