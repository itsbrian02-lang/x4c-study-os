// Minimal seekable byte-stream abstractions used by the InkCards core so the
// same parsing/serialisation code runs against an SD-card file on the device
// and against an in-memory buffer in host unit tests.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace inkcards {

class ByteReader {
 public:
  virtual ~ByteReader() = default;
  virtual bool seek(uint32_t pos) = 0;
  virtual uint32_t position() const = 0;
  virtual uint32_t size() const = 0;
  virtual size_t read(void* dst, size_t n) = 0;
};

class ByteWriter {
 public:
  virtual ~ByteWriter() = default;
  virtual size_t write(const void* src, size_t n) = 0;
};

class MemoryReader : public ByteReader {
 public:
  MemoryReader(const uint8_t* data, uint32_t len) : data_(data), len_(data ? len : 0u) {}
  explicit MemoryReader(const std::vector<uint8_t>& v)
      : data_(v.data()), len_(v.size() > 0xFFFFFFFFULL ? 0xFFFFFFFFu : static_cast<uint32_t>(v.size())) {}

  bool seek(uint32_t pos) override {
    if (pos > len_) return false;
    pos_ = pos;
    return true;
  }
  uint32_t position() const override { return pos_; }
  uint32_t size() const override { return len_; }
  size_t read(void* dst, size_t n) override {
    if (pos_ >= len_ || dst == nullptr || data_ == nullptr || n == 0u) return 0u;
    const size_t avail = static_cast<size_t>(len_ - pos_);
    const size_t take = n < avail ? n : avail;
    std::memcpy(dst, data_ + pos_, take);
    pos_ += static_cast<uint32_t>(take);
    return take;
  }

 private:
  const uint8_t* data_;
  uint32_t len_;
  uint32_t pos_ = 0;
};

class MemoryWriter : public ByteWriter {
 public:
  size_t write(const void* src, size_t n) override {
    if (src == nullptr || n == 0u) return 0u;
    const auto* in = static_cast<const uint8_t*>(src);
    buf_.insert(buf_.end(), in, in + n);
    return n;
  }
  const std::vector<uint8_t>& bytes() const { return buf_; }
  std::vector<uint8_t>& bytes() { return buf_; }

 private:
  std::vector<uint8_t> buf_;
};

}  // namespace inkcards
