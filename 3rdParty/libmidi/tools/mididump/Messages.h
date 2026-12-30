
/** $VER: Messages.h (2026.05.25) P. Stuer **/

#pragma once

#include <cstdint>
#include <string>

extern std::string DescribeProgram(uint8_t programNumber) noexcept;
extern std::string DescribeDrumSet(uint8_t drumKit, bool isGS) noexcept;
extern std::string DescribeDrum(uint8_t drumKit, uint8_t programNumber, bool isGS) noexcept;
extern std::string DescribeControlChange(uint8_t d1, uint8_t d2) noexcept;
