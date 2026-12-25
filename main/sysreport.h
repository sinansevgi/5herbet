#pragma once

// Boot-time facts about the chip and its memory, written to the log.
// The memory report is the measurement every task stack and buffer is sized
// from (docs/LESSONS.md E26–E29): internal SRAM is the budget, not PSRAM.

namespace hb::sysreport {

// Chip model + revision, CPU MHz, flash and PSRAM size.
void logChip();

// Internal free / largest block / low-water, PSRAM free / largest block,
// and every task's stack headroom.
void logMemory();

}  // namespace hb::sysreport
