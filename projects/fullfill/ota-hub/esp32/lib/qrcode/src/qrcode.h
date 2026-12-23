// A QR code encoder for the payment screen: the QRIS text from the payment server becomes
// the modules the display draws. Byte mode, error correction level L (the largest modules for
// the screen's room), versions 1 to 14 (up to 458 bytes), the mask chosen by the standard's
// penalty rules. Plain C++ with no heap, so it is tested on the computer against another
// encoder (pio test -e native; test/test_qrcode).
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace qr {

constexpr int MAX_VERSION = 14;
constexpr int MAX_SIZE = 4 * MAX_VERSION + 17;  // modules on a side, 73
constexpr size_t MAX_TEXT = 458;                // bytes that fit version 14 at level L

class Code {
public:
  int size() const { return size_; }  // modules on a side; 0 when empty
  int version() const { return (size_ - 17) / 4; }
  int mask() const { return mask_; }
  bool dark(int x, int y) const {
    if (x < 0 || y < 0 || x >= size_ || y >= size_) return false;
    const int at = y * size_ + x;
    return (bits_[at >> 3] >> (at & 7)) & 1;
  }
  void clear() { size_ = 0; }

private:
  friend bool encode(const char *text, size_t length, Code &out, int forcedMask);
  int size_ = 0, mask_ = 0;
  uint8_t bits_[(MAX_SIZE * MAX_SIZE + 7) / 8];
};

// False if the text does not fit. `forcedMask` 0 to 7 is for the tests; -1 picks the best.
bool encode(const char *text, size_t length, Code &out, int forcedMask = -1);

}  // namespace qr
