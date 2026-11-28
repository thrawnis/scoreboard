// QR codes for the start screen (a port of qr.py): byte mode, versions 1-4 (21x21 to 33x33 modules),
// error correction M where it fits, else L; the mask is chosen by the standard's penalty rules.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace qr {

using Matrix = std::vector<std::vector<uint8_t>>;  // [row][column], 1 = dark

// The QR code for `text`, or an empty matrix if it won't fit in version 4.
Matrix matrix(const std::string &text);
// What a phone camera reads as "join this Wi-Fi network".
std::string wifiText(const std::string &ssid, const std::string &password);

}  // namespace qr
