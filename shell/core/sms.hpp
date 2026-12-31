// SPDX-License-Identifier: AGPL-3.0-or-later
// Text messages in the format modems use (3GPP TS 23.040 / 23.038 PDUs):
// GSM 7-bit and UCS-2, long messages split into parts.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bphone {

struct SmsPart { std::string pdu; int tpdu_octets; };      // hex, and the length AT+CMGS wants

struct SmsIn {
    std::string number, text;
    int ref = 0, total = 1, seq = 1;                       // long messages
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, tz_quarters = 0;
};

// Digits with an optional leading '+', also * and #. Empty if there is nothing dialable.
// Everything that goes into an AT command passes through here.
std::string clean_number(std::string_view);

std::vector<SmsPart> encode_sms(std::string_view number, std::string_view utf8, uint8_t ref);
std::optional<SmsIn> decode_deliver(std::string_view hex);
std::optional<SmsIn> decode_submit(std::string_view hex);  // for the simulated modem and the tests
int sms_parts(std::string_view utf8);                      // how many parts a text will take

} // namespace bphone
