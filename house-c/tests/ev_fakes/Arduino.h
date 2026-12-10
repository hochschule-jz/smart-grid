#ifndef HOUSE_C_TEST_ARDUINO_H
#define HOUSE_C_TEST_ARDUINO_H

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <type_traits>

constexpr uint8_t LOW = 0;
constexpr uint8_t HIGH = 1;
constexpr uint8_t INPUT = 0;
constexpr uint8_t OUTPUT = 1;
constexpr uint8_t LED_BUILTIN = 13;

struct __FlashStringHelper;
#define F(value) (reinterpret_cast<const __FlashStringHelper *>(value))

namespace TestArduino {
inline uint32_t now = 0;
inline std::array<int, 20> inputs{};
inline std::array<int, 20> outputs{};
inline std::array<int, 20> modes{};
inline std::array<unsigned, 20> highWrites{};
inline std::array<unsigned, 20> pwmWrites{};
}  // namespace TestArduino

inline uint32_t millis() { return TestArduino::now; }
inline void pinMode(uint8_t pin, uint8_t mode) { TestArduino::modes.at(pin) = mode; }
inline int digitalRead(uint8_t pin) { return TestArduino::inputs.at(pin); }
inline void digitalWrite(uint8_t pin, uint8_t value) {
  TestArduino::outputs.at(pin) = value;
  if (value == HIGH) ++TestArduino::highWrites.at(pin);
}
inline void analogWrite(uint8_t pin, int value) {
  TestArduino::outputs.at(pin) = value;
  ++TestArduino::pwmWrites.at(pin);
}

class FakeSerial {
 public:
  void begin(unsigned long rate) { baud = rate; }
  int available() const { return static_cast<int>(input_.size()); }
  int availableForWrite() const { return writeSpace; }

  int read() {
    if (input_.empty()) return -1;
    const int value = input_.front();
    input_.pop_front();
    return value;
  }

  void receive(const std::string &bytes) {
    for (unsigned char byte : bytes) input_.push_back(byte);
  }

  std::size_t write(uint8_t byte) { return write(&byte, 1); }
  std::size_t write(const uint8_t *bytes, std::size_t count) {
    assert(count <= static_cast<std::size_t>(writeSpace));
    output.append(reinterpret_cast<const char *>(bytes), count);
    return count;
  }

  std::size_t print(char value) { return write(static_cast<uint8_t>(value)); }
  std::size_t print(const char *text) {
    return write(reinterpret_cast<const uint8_t *>(text), std::char_traits<char>::length(text));
  }
  std::size_t print(const __FlashStringHelper *text) {
    return print(reinterpret_cast<const char *>(text));
  }
  template <typename T, typename = std::enable_if_t<std::is_integral_v<T>>>
  std::size_t print(T value) { return print(std::to_string(value).c_str()); }

  std::size_t println() { return print("\r\n"); }
  template <typename T>
  std::size_t println(T value) { return print(value) + println(); }

  unsigned long baud = 0;
  int writeSpace = 64;
  std::string output;

 private:
  std::deque<uint8_t> input_;
};

inline FakeSerial Serial;

#endif
