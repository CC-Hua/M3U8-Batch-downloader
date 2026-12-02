#pragma once
#include "common.h"

bool AesDecrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& iv, bool ecb, const std::vector<uint8_t>& input, std::vector<uint8_t>& output);
std::vector<uint8_t> IvFromSequence(uint64_t seq);
