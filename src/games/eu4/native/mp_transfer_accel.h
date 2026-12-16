#pragma once
#include <cstdint>
#include "mp_transfer.h"

namespace eu4_mp {

bool InitMpTransferAccel(uintptr_t eu4_base, const char* log_path, const ckit::mp::MpTransferPolicy& pol = {});

void ShutdownMpTransferAccel(bool process_terminating = false);

bool ProbeSteamSendPacketInMappedPeForTest(uintptr_t mapped_base,
                                           bool is_live_relocated,
                                           uint32_t& out_fn_rva,
                                           uint32_t& out_nagle_imm_rva);

}
