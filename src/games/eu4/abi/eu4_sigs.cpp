#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "eu4_sigs.h"
#include "eu4_rvas.h"
#include "x64_len_dec.h"
#include "sig_engine.h"
#include "sig_solver.h"
#include "ctfi.h"
#include "body_contract.h"
#include "eu4_body_contracts.h"
#include "eu4_sigs_table.inl"

#include <cstdio>
#include <cstring>
#include <vector>

namespace eu4_sigs {

namespace {

using namespace eu4_sigs_tbl;

SubsystemCaps g_active_caps = {};
sig_engine::OverrideTable g_active_overrides = {};

static constexpr size_t kExtraBaseBytes    = 485u;
static constexpr size_t kContractMaskBytes = 32u;
static constexpr size_t kContractBlobBytes = 5u + kContractMaskBytes;
static constexpr size_t kExtraBlobSize     = kExtraBaseBytes + kContractBlobBytes;

uint64_t ComputeContractTableHash() noexcept {
    static constexpr sig_engine::BodyContract kContracts[] = {
#define EU4_CONTRACT_ENTRY(nm, hs, dh1, dh2, bh1, bh2) \
        { nm, 0u, dh1, dh2, bh1, bh2 },
        EU4_BODY_CONTRACT_SLOTS(EU4_CONTRACT_ENTRY)
        EU4_VTABLE_BODY_CONTRACT_SLOTS(EU4_CONTRACT_ENTRY)
#undef EU4_CONTRACT_ENTRY
    };
    return sig_engine::ComputeContractTableHash(kContracts, std::size(kContracts));
}

void SleepHookSpec(eu4::HookSpec& hs) noexcept {
    hs.rva      = 0;
    hs.len      = 0;
    hs.near_len = 0;
    std::memset(hs.prologue, 0, sizeof(hs.prologue));
}

void SleepVTableHookSpec(eu4::VTableHookSpec& vhs) noexcept {
    vhs.slot_rva = 0;
    vhs.fn_rva   = 0;
}

void ApplyBodyContractsCold(const sig_engine::PeView& pe,
                            SigResolveReport& out,
                            uint8_t mode_raw,
                            uint8_t* contract_blob) noexcept {
    out.body_contracts_checked       = 0u;
    out.body_contracts_slept         = 0u;
    out.body_contract_slept_names[0] = '\0';
    std::memset(contract_blob, 0, kContractBlobBytes);
    if (mode_raw == 0u) return;

    const auto mode = (mode_raw >= 2u) ? sig_engine::BodyContractMode::kStrictBody
                                       : sig_engine::BodyContractMode::kStructDispSafe;
    uint8_t slept_mask[kContractMaskBytes]{};
    size_t name_pos = 0u;
    size_t slot_idx = 0u;

    auto check_slot = [&](const char* name, eu4::HookSpec& hs,
                          uint64_t dh1, uint64_t dh2, uint64_t bh1, uint64_t bh2) noexcept {
        const size_t idx = slot_idx++;
        if (hs.rva == 0u || hs.near_len < 5u || (dh1 == 0ULL && bh1 == 0ULL)) return;
        ++out.body_contracts_checked;
        sig_engine::BodyContractEntry spec{name, 0u, dh1, dh2, bh1, bh2};
        if (!sig_engine::VerifyBodyContract(pe, static_cast<uint32_t>(hs.rva), spec, mode)) {
            SleepHookSpec(hs);
            if (idx < kContractMaskBytes * 8u) {
                slept_mask[idx >> 3] |= static_cast<uint8_t>(1u << (idx & 7u));
            }
            ++out.body_contracts_slept;
            sig_engine::AppendSleptContractName(out.body_contract_slept_names, sizeof(out.body_contract_slept_names), name_pos, name);
        }
    };
#define EU4_CHECK_CONTRACT(nm, hs, dh1, dh2, bh1, bh2) \
    check_slot(nm, eu4::hs, dh1, dh2, bh1, bh2);
    EU4_BODY_CONTRACT_SLOTS(EU4_CHECK_CONTRACT)
#undef EU4_CHECK_CONTRACT

    auto check_vslot = [&](const char* name, eu4::VTableHookSpec& vhs,
                           uint64_t dh1, uint64_t dh2, uint64_t bh1, uint64_t bh2) noexcept {
        const size_t idx = slot_idx++;
        if (vhs.slot_rva == 0u || vhs.fn_rva == 0u || (dh1 == 0ULL && bh1 == 0ULL)) return;
        ++out.body_contracts_checked;
        sig_engine::BodyContractEntry spec{name, 0u, dh1, dh2, bh1, bh2};
        if (!sig_engine::VerifyBodyContract(pe, static_cast<uint32_t>(vhs.fn_rva), spec, mode)) {
            SleepVTableHookSpec(vhs);
            if (idx < kContractMaskBytes * 8u) {
                slept_mask[idx >> 3] |= static_cast<uint8_t>(1u << (idx & 7u));
            }
            ++out.body_contracts_slept;
            sig_engine::AppendSleptContractName(out.body_contract_slept_names, sizeof(out.body_contract_slept_names), name_pos, name);
        }
    };
#define EU4_CHECK_VTABLE_CONTRACT(nm, vhs, dh1, dh2, bh1, bh2) \
    check_vslot(nm, eu4::vhs, dh1, dh2, bh1, bh2);
    EU4_VTABLE_BODY_CONTRACT_SLOTS(EU4_CHECK_VTABLE_CONTRACT)
#undef EU4_CHECK_VTABLE_CONTRACT

    const uint16_t checked16 = static_cast<uint16_t>(out.body_contracts_checked);
    const uint16_t slept16   = static_cast<uint16_t>(out.body_contracts_slept);
    contract_blob[0] = mode_raw;
    std::memcpy(contract_blob + 1, &checked16, 2);
    std::memcpy(contract_blob + 3, &slept16,   2);
    std::memcpy(contract_blob + 5, slept_mask, kContractMaskBytes);
}

void ApplyBodyContractsWarm(const uint8_t* contract_blob,
                            SigResolveReport& out,
                            uint8_t mode_raw) noexcept {
    out.body_contracts_checked       = 0u;
    out.body_contracts_slept         = 0u;
    out.body_contract_slept_names[0] = '\0';
    if (mode_raw == 0u) return;

    uint16_t checked16 = 0u;
    uint16_t slept16   = 0u;
    uint8_t slept_mask[kContractMaskBytes]{};
    std::memcpy(&checked16, contract_blob + 1, 2);
    std::memcpy(&slept16,   contract_blob + 3, 2);
    std::memcpy(slept_mask, contract_blob + 5, kContractMaskBytes);
    out.body_contracts_checked = checked16;
    out.body_contracts_slept   = slept16;
    if (slept16 == 0u) return;

    size_t name_pos = 0u;
    size_t slot_idx = 0u;
    auto replay_slot = [&](const char* name, eu4::HookSpec& hs) noexcept {
        const size_t idx = slot_idx++;
        if (idx < kContractMaskBytes * 8u &&
            (slept_mask[idx >> 3] & static_cast<uint8_t>(1u << (idx & 7u))) != 0u) {
            SleepHookSpec(hs);
            sig_engine::AppendSleptContractName(out.body_contract_slept_names, sizeof(out.body_contract_slept_names), name_pos, name);
        }
    };
#define EU4_REPLAY_CONTRACT(nm, hs, dh1, dh2, bh1, bh2) \
    replay_slot(nm, eu4::hs);
    EU4_BODY_CONTRACT_SLOTS(EU4_REPLAY_CONTRACT)
#undef EU4_REPLAY_CONTRACT

    auto replay_vslot = [&](const char* name, eu4::VTableHookSpec& vhs) noexcept {
        const size_t idx = slot_idx++;
        if (idx < kContractMaskBytes * 8u &&
            (slept_mask[idx >> 3] & static_cast<uint8_t>(1u << (idx & 7u))) != 0u) {
            SleepVTableHookSpec(vhs);
            sig_engine::AppendSleptContractName(out.body_contract_slept_names, sizeof(out.body_contract_slept_names), name_pos, name);
        }
    };
#define EU4_REPLAY_VTABLE_CONTRACT(nm, vhs, dh1, dh2, bh1, bh2) \
    replay_vslot(nm, eu4::vhs);
    EU4_VTABLE_BODY_CONTRACT_SLOTS(EU4_REPLAY_VTABLE_CONTRACT)
#undef EU4_REPLAY_VTABLE_CONTRACT
}

double QpcMs(LARGE_INTEGER t0, LARGE_INTEGER t1, LARGE_INTEGER freq) {
    return (static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0) / static_cast<double>(freq.QuadPart);
}

inline bool AllNonZero(const std::vector<uint32_t>& vals, std::initializer_list<uint16_t> ids) {
    for (uint16_t id : ids) {
        if (id >= vals.size() || vals[id] == 0) return false;
    }
    return true;
}

void EvaluateSubsystemCaps(const std::vector<uint32_t>& s,
                           const std::vector<uint32_t>& o,
                           const uint8_t gov_bytes[5],
                           uint32_t tok_lexer_gt,
                           uint32_t tok_lexer_lt,
                           SubsystemCaps& c) {
    c = SubsystemCaps{};

    c.core_engine = AllNonZero(s, {
        SYM_RVA_g_GameState, SYM_RVA_g_CountryMgr,
        SYM_kHookDailyUpdate, SYM_kHookDailySub, SYM_kHookMonthlySub,
        SYM_kHookProvReset, SYM_kHookCountryCalcMod
    });

    c.var_accel = c.core_engine && AllNonZero(s, {
        SYM_RVA_g_LocalVarMap, SYM_RVA_g_LocalVarDepth,
        SYM_RVA_EffGetSrcProvId, SYM_RVA_EffGetSrcCountry,
        SYM_RVA_TrigGetSrcProvId, SYM_RVA_TrigGetSrcCountry,
        SYM_RVA_CScope_Ctor, SYM_RVA_CScope_Dtor,
        SYM_RVA_ReadFixedPoint, SYM_RVA_ReadError,
        SYM_RVA_Vtbl_SetVarEff, SYM_RVA_Vtbl_ChangeVarEff, SYM_RVA_Vtbl_SubVarEff,
        SYM_RVA_Vtbl_MulVarEff, SYM_RVA_Vtbl_DivVarEff,
        SYM_RVA_Vtbl_CheckVarTrig, SYM_RVA_Vtbl_IsEqVarTrig,
        SYM_kVHookSetVarEff_slot, SYM_kVHookSetVarEff_fn,
        SYM_kVHookChangeVarEff_slot, SYM_kVHookChangeVarEff_fn,
        SYM_kVHookSubVarEff_slot, SYM_kVHookSubVarEff_fn,
        SYM_kVHookMulVarEff_slot, SYM_kVHookMulVarEff_fn,
        SYM_kVHookDivVarEff_slot, SYM_kVHookDivVarEff_fn,
        SYM_kVHookRoundVarEff_slot, SYM_kVHookRoundVarEff_fn,
        SYM_kVHookSqrtVarEff_slot, SYM_kVHookSqrtVarEff_fn,
        SYM_kVHookModVarEff_slot, SYM_kVHookModVarEff_fn,
        SYM_kVHookCheckVarTrig_slot, SYM_kVHookCheckVarTrig_fn,
        SYM_kVHookIsEqVarTrig_slot, SYM_kVHookIsEqVarTrig_fn,
        SYM_kVHookVarArithTrig_slot, SYM_kVHookVarArithTrig_fn,
        SYM_kVHookWriteMembers_slot, SYM_kVHookWriteMembers_fn,
        SYM_kVHookReadMember_slot, SYM_kVHookReadMember_fn,
        SYM_kVHookProvWriteMem_slot, SYM_kVHookProvWriteMem_fn,
        SYM_kVHookCountryWriteMem_slot, SYM_kVHookCountryWriteMem_fn,
        SYM_kVHookLocResolve_slot, SYM_kVHookLocResolve_fn,
        SYM_kHookGetFromScope,
        SYM_kHookGetVariable, SYM_kHookSetVariable, SYM_kHookHasVariable,
        SYM_kHookProvReset, SYM_kHookCountryReset, SYM_kHookMapClear, SYM_kHookChangeTags,
        SYM_kHookNativeMut1, SYM_kHookNativeMut2, SYM_kHookNativeMut3, SYM_kHookNativeMut4
    });

    c.flag_accel = c.core_engine && AllNonZero(s, {
        SYM_kHookFlagsSet, SYM_kHookFlagsClear, SYM_kHookFlagsClearAll,
        SYM_kVHookHasProvFlag_slot, SYM_kVHookHasProvFlag_fn,
        SYM_kVHookHasCountryFlag_slot, SYM_kVHookHasCountryFlag_fn,
        SYM_kVHookFlagsReadMember_slot, SYM_kVHookFlagsReadMember_fn,
        SYM_RVA_Vtbl_HasProvFlag, SYM_RVA_Vtbl_HasCountryFlag,
        SYM_RVA_Vtbl_HasGlobalFlag, SYM_RVA_Vtbl_TrigHadProvFlag,
        SYM_RVA_Vtbl_SetProvFlagEff, SYM_RVA_Vtbl_ClrProvFlagEff,
        SYM_RVA_Vtbl_SetGlobFlagEff, SYM_RVA_Vtbl_ClrGlobFlagEff,
        SYM_RVA_ProvGetFlagDate
    });

    c.bytecode_effects = c.core_engine && AllNonZero(s, {
        SYM_RVA_EffGetSrcProvId, SYM_RVA_EffGetSrcCountry,
        SYM_RVA_TrigGetSrcProvId, SYM_RVA_TrigGetSrcCountry,
        SYM_RVA_CScope_Ctor, SYM_RVA_CScope_Dtor,
        SYM_RVA_g_ProvGroupMgr, SYM_RVA_LookupProvGroup, SYM_RVA_LookupRegion, SYM_RVA_LookupArea,
        SYM_RVA_ProvAddTempMod, SYM_RVA_ProvRemTempMod, SYM_RVA_ProvCalcRevolt, SYM_RVA_ProvCalcMod,
        SYM_RVA_Fn_ExportEval1, SYM_RVA_Fn_ExportEval2,
        SYM_RVA_Vtbl_ExportVarEff, SYM_RVA_Vtbl_CEventScope, SYM_RVA_Vtbl_CModifier, SYM_RVA_Vtbl_CModArr,
        SYM_RVA_Vtbl_IfEff, SYM_RVA_Vtbl_RegionEff, SYM_RVA_Vtbl_WhileEff, SYM_RVA_Vtbl_CustomTooltip,
        SYM_RVA_Vtbl_AddProvModEff, SYM_RVA_Vtbl_RemProvModEff,
        SYM_RVA_Vtbl_AddCtryModEff, SYM_RVA_Vtbl_RemCtryModEff,
        SYM_RVA_Vtbl_EstateEff1, SYM_RVA_Vtbl_EstateEff2,
        SYM_RVA_Vtbl_ScopeSwitchEff, SYM_RVA_Vtbl_TrigSwitchEff,
        SYM_kVHookIfEff_slot, SYM_kVHookIfEff_fn,
        SYM_kVHookEveryProvEff_slot, SYM_kVHookEveryProvEff_fn,
        SYM_kVHookEveryOwnedEff_slot, SYM_kVHookEveryOwnedEff_fn,
        SYM_kVHookEveryCountryEff_slot, SYM_kVHookEveryCountryEff_fn,
        SYM_kVHookProvGroupEff_slot, SYM_kVHookProvGroupEff_fn,
        SYM_kVHookProvGroup2Eff_slot, SYM_kVHookProvGroup2Eff_fn,
        SYM_kVHookRegionEff_slot, SYM_kVHookRegionEff_fn,
        SYM_kVHookProvList6783E0_slot, SYM_kVHookProvList6783E0_fn,
        SYM_kVHookWhileEff_slot, SYM_kVHookWhileEff_fn,
        SYM_kVHookExportVarEff_slot, SYM_kVHookExportVarEff_fn,
        SYM_kVHookScopeSwitchEff_slot, SYM_kVHookScopeSwitchEff_fn,
        SYM_kVHookTriggerSwitchEff_slot, SYM_kVHookTriggerSwitchEff_fn,
        SYM_kVHookChangeBaseDevEff_slot, SYM_kVHookChangeBaseDevEff_fn,
        SYM_kCompoundEffFnRva,
        SYM_kCompoundEffSlots_0_, SYM_kCompoundEffSlots_1_, SYM_kCompoundEffSlots_2_, SYM_kCompoundEffSlots_3_,
        SYM_kCompoundEffSlots_4_, SYM_kCompoundEffSlots_5_, SYM_kCompoundEffSlots_6_, SYM_kCompoundEffSlots_7_
    });

    c.bytecode_triggers = c.core_engine && AllNonZero(s, {
        SYM_kHookAndTrig, SYM_RVA_Fn_AndTrigEval, SYM_kHookEventCanTrigger,
        SYM_kVHookOrTrig_slot, SYM_kVHookOrTrig_fn,
        SYM_kVHookNotTrig_slot, SYM_kVHookNotTrig_fn,
        SYM_kVHookAnyProvTrig_slot, SYM_kVHookAnyProvTrig_fn,
        SYM_kVHookAnyCountryTrig_slot, SYM_kVHookAnyCountryTrig_fn,
        SYM_kVHookAnyKnownCountryTrig_slot, SYM_kVHookAnyKnownCountryTrig_fn,
        SYM_kVHookScopeSwitchTrig_slot, SYM_kVHookScopeSwitchTrig_fn,
        SYM_kVHookAndBoolWrap_slot, SYM_kVHookAndBoolWrap_fn,
        SYM_kVHookHasProvModTrig_slot, SYM_kVHookHasProvModTrig_fn,
        SYM_kVHookHasCtryModTrig_slot, SYM_kVHookHasCtryModTrig_fn,
        SYM_RVA_TrigGetSrcProvId, SYM_RVA_TrigGetSrcCountry,
        SYM_RVA_g_ProvGroupMgr, SYM_RVA_g_DiploCondMgr, SYM_RVA_g_EmptyDiploCond, SYM_RVA_LookupArea,
        SYM_RVA_Fn_GetProvData9AA80, SYM_RVA_Fn_CtryD18Query, SYM_RVA_CheckDlcFlag,
        SYM_RVA_ResolveTargetScope, SYM_RVA_GetCountryGov, SYM_RVA_GovCheck7AC920,
        SYM_RVA_GetOverlord, SYM_RVA_GovAttr7B1A80, SYM_RVA_GovRef7A6020, SYM_RVA_GovRef7A6650,
        SYM_RVA_Fn_GetDefaultGov, SYM_RVA_Fn_GetFallbackGov, SYM_RVA_Fn_GovNoEstates, SYM_RVA_Fn_GetGovCategory,
        SYM_RVA_Fn_ResolveRelig, SYM_RVA_Fn_ResolveReligGrp, SYM_RVA_Fn_ResolveCult, SYM_RVA_Fn_ResolveCultGrp,
        SYM_RVA_HasDlcEval, SYM_RVA_GetDateYear, SYM_RVA_CtryGetTolCore, SYM_RVA_Fn_LookupContinent,
        SYM_RVA_g_Dlc_A62, SYM_RVA_g_Dlc_A63, SYM_RVA_g_Dlc_A64, SYM_RVA_g_Dlc_A65,
        SYM_RVA_g_Dlc_A66, SYM_RVA_g_Dlc_A67, SYM_RVA_g_Dlc_A68, SYM_RVA_g_Dlc_A69,
        SYM_RVA_g_Dlc_A6A, SYM_RVA_g_Dlc_A6B, SYM_RVA_g_Dlc_A6C,
        SYM_RVA_Vtbl_CEventScope, SYM_RVA_Vtbl_OrTrig, SYM_RVA_Vtbl_NotTrig,
        SYM_RVA_Vtbl_AndBoolWrap, SYM_RVA_Vtbl_ScopeSwitchTrig,
        SYM_RVA_Vtbl_HasProvModTrig, SYM_RVA_Vtbl_HasCtryModTrig, SYM_RVA_Vtbl_HasDlcTrig,
        SYM_RVA_Vtbl_TrigGovReform, SYM_RVA_Vtbl_TrigGovAttr, SYM_RVA_Vtbl_TrigGovFlag,
        SYM_RVA_Vtbl_TrigOverlordB, SYM_RVA_Vtbl_TrigCtryInt, SYM_RVA_Vtbl_TrigProvPtr,
        SYM_RVA_Vtbl_TrigIsYear, SYM_RVA_Vtbl_TrigAi, SYM_RVA_Vtbl_TrigIsAtWar, SYM_RVA_Vtbl_TrigIsSubject,
        SYM_RVA_Vtbl_TrigReligTol, SYM_RVA_Vtbl_TrigIsCapital, SYM_RVA_Vtbl_TrigAlways,
        SYM_RVA_Vtbl_TrigOwnedBy, SYM_RVA_Vtbl_TrigIsCity, SYM_RVA_Vtbl_TrigIsCityRaw, SYM_RVA_Vtbl_TrigIsColony,
        SYM_RVA_Vtbl_TrigProv958Bit6, SYM_RVA_Vtbl_TrigProvBit3, SYM_RVA_Vtbl_TrigProvPtr550, SYM_RVA_Vtbl_TrigProvPtr388,
        SYM_RVA_Vtbl_TrigHasBuilding, SYM_RVA_Vtbl_TrigProvId, SYM_RVA_Vtbl_TrigExistsTag, SYM_RVA_Vtbl_TrigTag,
        SYM_RVA_Vtbl_TrigSubjOfType, SYM_RVA_Vtbl_TrigSubjOfType1,
        SYM_RVA_Vtbl_TrigGovernment, SYM_RVA_Vtbl_TrigReligion, SYM_RVA_Vtbl_TrigReligGroup,
        SYM_RVA_Vtbl_TrigCulture, SYM_RVA_Vtbl_TrigCultGroup,
        SYM_RVA_Vtbl_TrigInstProg, SYM_RVA_Vtbl_TrigArea, SYM_RVA_Vtbl_TrigProv42C,
        SYM_RVA_Vtbl_TrigCtryIdea, SYM_RVA_Vtbl_TrigProvEstate, SYM_RVA_Vtbl_TrigRelig2,
        SYM_RVA_Vtbl_TrigCtryE1C, SYM_RVA_Vtbl_TrigRulerAdm, SYM_RVA_Vtbl_TrigRulerDip, SYM_RVA_Vtbl_TrigRulerMil,
        SYM_RVA_Vtbl_TrigCtryD18_6, SYM_RVA_Vtbl_TrigCtryD18_5, SYM_RVA_Vtbl_TrigCtry1C7C,
        SYM_RVA_Vtbl_TrigNumOfCities, SYM_RVA_Vtbl_TrigHasAnyDis, SYM_RVA_Vtbl_TrigIsEoC,
        SYM_RVA_Vtbl_TrigCurrentAge, SYM_RVA_Vtbl_TrigContinent, SYM_RVA_Vtbl_TrigIsMonth,
        SYM_RVA_Fn_TrigGovRef, SYM_RVA_Fn_TrigGovAttr, SYM_RVA_Fn_TrigGovFlag,
        SYM_RVA_Fn_TrigOverlordB, SYM_RVA_Fn_TrigCtryInt, SYM_RVA_Fn_TrigProvPtr,
        SYM_RVA_Fn_TrigIsYear, SYM_RVA_Fn_TrigAi, SYM_RVA_Fn_TrigIsAtWar, SYM_RVA_Fn_TrigIsSubj,
        SYM_RVA_Fn_TrigHasGlobFlag, SYM_RVA_Fn_TrigReligTol, SYM_RVA_Fn_TrigIsCapital,
        SYM_RVA_Fn_TrigIsCityRaw, SYM_RVA_Fn_TrigIsColony,
        SYM_RVA_Fn_TrigProv958Bit6, SYM_RVA_Fn_TrigProvBit3, SYM_RVA_Fn_TrigProvPtr550, SYM_RVA_Fn_TrigProvPtr388,
        SYM_RVA_Fn_TrigHasBuilding, SYM_RVA_Fn_TrigProvId, SYM_RVA_Fn_TrigExistsTag,
        SYM_RVA_Fn_TrigInstProg, SYM_RVA_Fn_TrigHadPFlag, SYM_RVA_Fn_TrigArea,
        SYM_RVA_Fn_TrigNumOfCities, SYM_RVA_Fn_TrigHasAnyDis, SYM_RVA_Fn_TrigIsEoC,
        SYM_RVA_Fn_TrigCurrentAge, SYM_RVA_Fn_TrigContinent
    });

    c.parser_accel = (tok_lexer_gt != 0u && tok_lexer_lt != 0u) && AllNonZero(s, {
        SYM_kVHookTextLexerGnt_slot, SYM_kVHookTextLexerGnt_fn, SYM_RVA_Fn_LexerGetNextToken,
        SYM_kHookReadFixedPoint, SYM_RVA_Fn_LexerQuotedStr,
        SYM_RVA_g_TokenMap, SYM_RVA_Fn_TokenMapLookup,
        SYM_RVA_g_TokenTableInit, SYM_RVA_g_DynTokensBeg, SYM_RVA_g_DynTokensEnd,
        SYM_RVA_Vtbl_MemoryStream, SYM_RVA_Fn_CrtIsspace,
        SYM_kHookPhysfsPlatformStat, SYM_kHookPhysfsPlatformOpenRead, SYM_kHookPhysfsPlatformDelete,
        SYM_RVA_Fn_PhysfsFileTimeToUnix, SYM_RVA_Fn_PhysfsSetErr,
        SYM_RVA_Fn_PhysfsWinErrMap, SYM_RVA_Fn_PhysfsReadBytes,
        SYM_RVA_Fn_Md5Update, SYM_RVA_Fn_MsvcStrAssign,
        SYM_kHookCalcChecksumHashFile, SYM_kHookMetaCond, SYM_kHookMetaParam
    });

    c.slab_alloc = AllNonZero(s, {
        SYM_RVA_g_CrtHeap,
        SYM_RVA_Iat_HeapAlloc, SYM_RVA_Iat_HeapFree, SYM_RVA_Iat_HeapReAlloc, SYM_RVA_Iat_HeapSize
    });

    c.zip_accel = AllNonZero(s, {
        SYM_kHookZipDeflateStream, SYM_kHookZipExtractFile
    });

    c.mp_transfer = AllNonZero(s, {
        SYM_RVA_Fn_NakamaSendInt, SYM_RVA_Fn_ReaderMacro, SYM_RVA_Fn_Base64Decode,
        SYM_RVA_Fn_VecCharInsert, SYM_RVA_Fn_WriterWriteKey, SYM_RVA_Fn_WriterOpenBrace,
        SYM_RVA_Fn_WriterCloseBrace, SYM_RVA_Fn_WriterWriteString,
        SYM_kHookLargeFileDtor, SYM_kHookLargeFileStart, SYM_kHookLargeFileAccept,
        SYM_kHookLargeFileSendNext, SYM_kHookLargeFileUpdate, SYM_kHookNakamaSend,
        SYM_kHookReaderReadBlob, SYM_kHookWriterWriteBlob
    });

    c.frame_governor = c.core_engine && AllNonZero(s, {
        SYM_RVA_g_GfxContext, SYM_kHookAppUpdateOneFrame, SYM_kHookYieldToRender, SYM_kHookInGameRender
    });

    c.speed5_decouple = c.frame_governor && AllNonZero(s, {
        SYM_RVA_Fn_GameStateUpdate, SYM_RVA_Fn_HasBlockingPop,
        SYM_kHookInGameIdle, SYM_kHookAlertMgrUpdate, SYM_kHookTopBarUpdate,
        SYM_kHookHREStripUpdate, SYM_kHookUpdateSession
    }) && AllNonZero(o, {
        OID_OFF_Idler_PopupCount, OID_OFF_Idler_DialogCount, OID_OFF_Idler_DeltaTime,
        OID_OFF_Idler_App, OID_OFF_Idler_PopupMgr, OID_OFF_Idler_PendingAutoSave,
        OID_OFF_Idler_PendingSaveSync, OID_OFF_Idler_GfxContext, OID_OFF_Idler_LobbyChat,
        OID_OFF_Idler_MenuConsole, OID_OFF_Idler_ShownEventsBeg
    });

    c.sim_cache = c.core_engine && AllNonZero(s, {
        SYM_kHookGetRelativeStrength, SYM_kHookProvGetTax, SYM_kHookProvGetProd, SYM_kHookProvGetManp,
        SYM_kHookProvCalcModInvalid, SYM_kHookClimateWinter, SYM_kHookProvPruneMods,
        SYM_kHookDiploSetRelEntry, SYM_kHookDiploClear, SYM_kHookCtryRebuildAtWar,
        SYM_kHookCtryUpdateWarLists, SYM_kHookCtrySetOverlord, SYM_kHookCtryInit,
        SYM_kHookProvSetOwner, SYM_kHookProvSetFortMaint, SYM_kHookGSInitSavegame,
        SYM_RVA_Fn_MsvcStrAssign, SYM_RVA_Fn_CalcStrMaxFL, SYM_RVA_Fn_CalcStrCur,
        SYM_RVA_Const_RelStrBase, SYM_RVA_Const_RelStrSubjWt, SYM_RVA_Const_RelStrAllyWt,
        SYM_RVA_Fn_DbgLoggerInst, SYM_RVA_Fn_GetStaticMods, SYM_RVA_Fn_StrTidy,
        SYM_RVA_Fn_VecDtor08EAC0, SYM_RVA_Fn_VecDtor094300, SYM_RVA_Fn_VecDtor0943E0, SYM_RVA_Fn_VecDtor094E60,
        SYM_RVA_g_TagReb, SYM_RVA_g_TagPir, SYM_RVA_g_TagNat,
        SYM_RVA_g_TagExcl0, SYM_RVA_g_TagExcl1, SYM_RVA_g_TagExcl2,
        SYM_RVA_g_ModHookMgr, SYM_RVA_Fn_OpNew, SYM_RVA_Fn_CopyStaticMod,
        SYM_RVA_Fn_CModAddScaled, SYM_RVA_Fn_CModAddRef, SYM_RVA_Fn_CModAddOwned, SYM_RVA_Fn_CModScale,
        SYM_RVA_Fn_SmallArrInsert, SYM_RVA_Fn_VecStrClear, SYM_RVA_Fn_VecStrAssign, SYM_RVA_Fn_VecU32Reserve,
        SYM_RVA_g_GlobalMap, SYM_RVA_g_RebelCfg,
        SYM_RVA_Fn_IsOverseas, SYM_RVA_Fn_GetSubjectType,
        SYM_RVA_Fn_BorderPreSync, SYM_RVA_Fn_SetBorderDist,
        SYM_RVA_Fn_ResolveRebel, SYM_RVA_Fn_ProvGetUnrest
    });

    c.calcmod_accel = c.core_engine && AllNonZero(s, {
        SYM_RVA_CalcMod_SlotTable120, SYM_RVA_CalcMod_LoopSite,
        SYM_RVA_CalcMod_Clear1_Start, SYM_RVA_CalcMod_Clear1_Resume, SYM_RVA_CalcMod_Clear1_Skip,
        SYM_RVA_CalcMod_Clear2_Start, SYM_RVA_CalcMod_Clear2_Resume, SYM_RVA_CalcMod_Clear2_Skip,
        SYM_kHookCountryCalcMod, SYM_RVA_Fn_ProvModCalc36, SYM_RVA_Tbl_ProvCalc36,
        SYM_kHookCopyStaticModAssign,
        SYM_RVA_CScope_Dtor, SYM_RVA_Fn_GetStaticMods, SYM_RVA_g_ModHookMgr,
        SYM_RVA_Fn_CModAddRef, SYM_RVA_Fn_SmallArrResize, SYM_RVA_Vtbl_EventScope,
        SYM_RVA_g_ProfEnabled, SYM_RVA_g_ProfDisabled, SYM_RVA_g_IdeaTechDiscount,
        SYM_RVA_g_EstateHappyThresh, SYM_RVA_g_EstateNeutralThr,
        SYM_RVA_g_ProfMinLow, SYM_RVA_g_ProfMaxLow, SYM_RVA_g_ProfMinHi, SYM_RVA_g_ProfMaxHi,
        SYM_RVA_Fn_GetInfScale, SYM_RVA_Fn_ScopeRootCtor, SYM_RVA_Fn_GetInf,
        SYM_RVA_Fn_IsModHidden, SYM_RVA_Fn_CModAssign, SYM_RVA_Fn_AgendaName, SYM_RVA_Fn_CModSetName,
        SYM_RVA_Fn_IsModDlcDis, SYM_RVA_Fn_GetTradeGoodDb, SYM_RVA_Fn_TradeGoodChk,
        SYM_RVA_Fn_GetProfMgr, SYM_RVA_Fn_GetTechMgr, SYM_RVA_Fn_GetDateYear
    });

    c.render_accel = AllNonZero(s, {
        SYM_RVA_g_2dWidgetDrawCount, SYM_kProbeOutlinerUpdate, SYM_kHookDiploAddActive,
        SYM_RVA_GfxDX9_SetVB, SYM_RVA_GfxDX9_SetIB, SYM_RVA_GfxDX9_SetConst,
        SYM_RVA_GfxDX9_SetTex, SYM_RVA_GfxDX9_SetScissor, SYM_RVA_GfxDX9_CreateCtx,
        SYM_RVA_GfxDX9_Reset, SYM_RVA_GfxDX9_Present,
        SYM_RVA_Fn_GfxDX9_Present, SYM_RVA_Fn_GfxDX9_CreateCtx, SYM_RVA_Fn_GfxDX9_Reset,
        SYM_RVA_Fn_GfxDX9_SetScissor, SYM_RVA_Fn_GfxDX9_SetIB, SYM_RVA_Fn_GfxDX9_SetVB,
        SYM_RVA_Fn_GfxDX9_SetConst, SYM_RVA_Fn_GfxDX9_SetTex
    });

    c.rk_accel = c.core_engine && AllNonZero(s, {
        SYM_kHookRefreshKnowledge, SYM_kHookUpdateTruce, SYM_kHookRelCheckA758C0,
        SYM_kHookRelUndA6BCF0, SYM_kHookCtryCheck35A470, SYM_kHookAiCalcProvVal, SYM_kHookCtryMonthlySerial,
        SYM_kHookProvSetOwner, SYM_kHookProvSetOwner2, SYM_kHookProvSetOwner3,
        SYM_kHookProvSetReligion, SYM_kHookProvAddCore, SYM_kHookProvRemCore,
        SYM_kHookProvXferClaim, SYM_kHookProvAddClaim, SYM_kHookProvRemClaim,
        SYM_RVA_RK_OuterLoopTop, SYM_RVA_RK_OuterLoopResume, SYM_RVA_RK_OuterLoopDone,
        SYM_RVA_RK_OuterFastSite, SYM_RVA_RK_OuterFallback,
        SYM_RVA_RK_InnerLoopStart, SYM_RVA_RK_InnerLoopResume, SYM_RVA_RK_InnerLoopEnd, SYM_RVA_RK_InnerLoopEndNext,
        SYM_RVA_AI_HarmLoopStart, SYM_RVA_AI_HarmLoopEnd,
        SYM_RVA_RelLoop1_Start, SYM_RVA_RelLoop1_Exit,
        SYM_RVA_RelLoop2_Start, SYM_RVA_RelLoop2_Resume, SYM_RVA_RelLoop2_Exit,
        SYM_RVA_WarRepLoop_Start, SYM_RVA_WarRepLoop_Resume, SYM_RVA_WarRepLoop_Exit,
        SYM_RVA_LoopC2C6F_Start, SYM_RVA_LoopC2C6F_Resume, SYM_RVA_LoopC2C6F_Exit,
        SYM_RVA_CheckDlcFlag, SYM_RVA_GetCountryGov, SYM_RVA_g_DlcFlag_187CE4,
        SYM_RVA_g_TagExcl0, SYM_RVA_g_TagExcl1, SYM_RVA_g_TagExcl2,
        SYM_RVA_Fn_GetTopOverlord, SYM_RVA_Fn_SameContOrDist, SYM_RVA_Fn_GetTordesillas,
        SYM_RVA_Fn_RkCheck2C6370, SYM_RVA_Fn_AiCalcProvValOne, SYM_RVA_Fn_AiParFor191F30,
        SYM_RVA_Fn_AiCommitProvVal, SYM_RVA_Fn_GovHarmCheck7B30D0, SYM_RVA_Fn_CtryCheck40A790,
        SYM_RVA_Fn_AiCheck099E40, SYM_RVA_Fn_RelLoop1_A6BCF0, SYM_RVA_Fn_RelLoop1_A6BEE0,
        SYM_RVA_Fn_RelLoop2_A67550, SYM_RVA_Fn_RelLoop2_A70000,
        SYM_RVA_Fn_CalcMod_Dtor93AE10, SYM_RVA_Fn_CalcMod_Ctor939EF0
    });

    c.mt_custom = c.core_engine && (gov_bytes[0] == 0xE8) && AllNonZero(s, {
        SYM_kHookRecalcEstate, SYM_kHookEstateIsValid, SYM_kHookEstateUpdatePriv,
        SYM_kHookGovReformIsPotential, SYM_kHookGovReformIsValid, SYM_kHookValidateReforms,
        SYM_RVA_UpdateGovName_LoopStart, SYM_RVA_UpdateGovName_Exit, SYM_RVA_Fn_GetAllGovNames,
        SYM_kHookDiploActionCond, SYM_kHookNewDiploVisible, SYM_kHookNewDiploAllowed, SYM_kHookNewDiploAIWill,
        SYM_kHookMonProg3E0C30, SYM_kHookMercCanHire, SYM_kHookAddAvailMercs,
        SYM_kHookUpdateTriggeredMods, SYM_kHookCTrigModEval, SYM_kHookGetLoyaltyEquil,
        SYM_kHookCtryMod34D160, SYM_kHookCtryMod34DEA0, SYM_kHookCtryMod2E1670,
        SYM_kVHookAddProvModEff_slot, SYM_kVHookAddProvModEff_fn,
        SYM_kVHookRemProvModEff_slot, SYM_kVHookRemProvModEff_fn,
        SYM_kVHookAddCtryModEff_slot, SYM_kVHookAddCtryModEff_fn,
        SYM_kVHookRemCtryModEff_slot, SYM_kVHookRemCtryModEff_fn,
        SYM_kVHookProvList6783E0_slot, SYM_kVHookProvList6783E0_fn,
        SYM_RVA_Fn_DisasterDbInst, SYM_RVA_Fn_RngSeed14C7420,
        SYM_RVA_Str_CountryCpp, SYM_RVA_Str_ProgressSuf,
        SYM_RVA_Fn_StartDisaster, SYM_RVA_Fn_FireOnEnd943D00, SYM_RVA_g_FireOnEndMgr,
        SYM_RVA_Fn_StrCtorCStr, SYM_RVA_Fn_StrAppend, SYM_RVA_Fn_SetVarD7C450, SYM_RVA_Fn_StrTidy,
        SYM_RVA_Fn_DiploTrigGetTag, SYM_RVA_Fn_GetTrigModMgr, SYM_RVA_Fn_GetDateYear,
        SYM_RVA_g_TagReb, SYM_RVA_g_TagPir, SYM_RVA_g_TagNat,
        SYM_RVA_g_TagExcl0, SYM_RVA_g_TagExcl1, SYM_RVA_g_TagExcl2,
        SYM_RVA_g_ProvGroupMgr, SYM_RVA_LookupProvGroup, SYM_RVA_LookupRegion,
        SYM_RVA_CScope_Ctor, SYM_RVA_CScope_Dtor, SYM_RVA_TrigGetSrcProvId, SYM_RVA_TrigGetSrcCountry,
        SYM_RVA_Vtbl_CEventScope, SYM_RVA_Vtbl_GovNameAndTrig, SYM_RVA_Vtbl_TrigMissionComp,
        SYM_RVA_Vtbl_TrigHasInstitution, SYM_RVA_Vtbl_TrigAnyOwnedProv, SYM_RVA_Vtbl_TrigTechLevel,
        SYM_RVA_Vtbl_TrigIsRnw, SYM_RVA_Vtbl_TrigIsFemale, SYM_RVA_Vtbl_TrigHasConsort,
        SYM_RVA_Vtbl_TrigSubjHolds, SYM_RVA_Vtbl_TrigWarWith, SYM_RVA_Vtbl_TrigDefWarWith,
        SYM_RVA_Vtbl_TrigOffWarWith, SYM_RVA_Vtbl_TrigAllianceWith, SYM_RVA_Vtbl_TrigIsRevTarget,
        SYM_RVA_Vtbl_TrigControlledBy, SYM_RVA_Vtbl_TrigGreatPowerRank
    });

    c.v4_daily_monthly = c.core_engine && AllNonZero(s, {
        SYM_RVA_Fn_DailyTbb1Dlc, SYM_RVA_Fn_ProvCalcTradePw,
        SYM_RVA_MonSub_PostLoopN2, SYM_RVA_MonSub_PostLoopEnd,
        SYM_kHookDailyTbb1, SYM_kHookDailyProvTbb1, SYM_kHookDailyProvTbb2,
        SYM_kHookProvCalcS12, SYM_kHookProvCalcS15, SYM_kHookProvCalcS21, SYM_kHookProvCalcS22,
        SYM_kHookProvUpdTradePow
    });

    c.v4_parallel_pool = AllNonZero(s, {
        SYM_RVA_AppRun_SetAffinityCall,
        SYM_RVA_g_ThreadPoolMain, SYM_RVA_g_ThreadPoolLowPrio,
        SYM_kHookThreadPoolInit, SYM_kHookThreadPoolWorker,
        SYM_kHookParallelFor, SYM_kHookParallelWait2
    });

    c.gov_mech_guard = AllNonZero(s, {
        SYM_kHookGovMechUiGuard, SYM_RVA_Str_GovMechBg
    });

    c.path_range = c.core_engine && AllNonZero(s, {
        SYM_RVA_g_MapDatabase, SYM_RVA_Fn_GetDefaultGov, SYM_RVA_Fn_GetFallbackGov,
        SYM_RVA_Fn_GetRangeBase, SYM_RVA_Fn_RangeMinDist, SYM_RVA_Fn_ProvDist,
        SYM_RVA_Fn_MapLine, SYM_RVA_Fn_RangeBonus, SYM_RVA_Fn_RelatedBonus,
        SYM_RVA_Fn_PortRange, SYM_RVA_g_RangeBonusVal,
        SYM_kHookIsProvInRange, SYM_kHookUpdatePortTable,
        SYM_kHookAiArmySearch, SYM_kHookUnitPathSearch, SYM_kHookUnitNeighbourMoves,
        SYM_kHookArmyHasMod, SYM_kHookArmyGetModVal, SYM_kHookRoughTravel,
        SYM_kHookEtsTableLookup, SYM_kHookCtryGetCachedMods
    });
}

struct WaveGExtras {
    uint32_t ld_fn           = 0;
    uint32_t act_fn          = 0;
    uint32_t act_ongoing_fn  = 0;
    uint32_t act_min_score_g = 0;
    uint32_t warscore_fn     = 0;
    uint32_t str_maxfl_fn    = 0;
    uint32_t corerange_fn    = 0;
};

bool ContainsBytes(const uint8_t* hay, size_t hlen, const uint8_t* needle, size_t nlen) {
    if (!hay || !needle || nlen == 0 || hlen < nlen) return false;
    const uint8_t* p = hay;
    const uint8_t* const pend = hay + (hlen - nlen + 1u);
    while (p < pend) {
        const void* hit = std::memchr(p, needle[0], static_cast<size_t>(pend - p));
        if (!hit) return false;
        const auto* hp = static_cast<const uint8_t*>(hit);
        if (std::memcmp(hp, needle, nlen) == 0) return true;
        p = hp + 1;
    }
    return false;
}

bool ContainsBytesAnchored(const uint8_t* hay, size_t hlen, const uint8_t* pat, size_t plen, size_t anchor_idx) {
    if (!hay || !pat || plen == 0 || hlen < plen || anchor_idx >= plen) return false;
    const uint8_t anchor = pat[anchor_idx];
    const uint8_t* p = hay + anchor_idx;
    const uint8_t* const pend = hay + hlen - (plen - anchor_idx) + 1u;
    while (p < pend) {
        const void* h = std::memchr(p, anchor, static_cast<size_t>(pend - p));
        if (!h) return false;
        const size_t off = static_cast<size_t>(static_cast<const uint8_t*>(h) - hay) - anchor_idx;
        if (std::memcmp(hay + off, pat, plen) == 0) return true;
        p = static_cast<const uint8_t*>(h) + 1u;
    }
    return false;
}

bool FnContainsCallTo(const sig_engine::PeView& pe, uint32_t fn_beg, uint32_t fn_end, uint32_t target_rva) {
    if (!target_rva || fn_end <= fn_beg + 5u || !pe.IsTextRva(fn_beg, fn_end - fn_beg)) return false;
    const uint8_t* base = pe.RvaToPtr(fn_beg, fn_end - fn_beg);
    if (!base) return false;
    const size_t sz = static_cast<size_t>(fn_end - fn_beg);
    const uint8_t* p = base;
    const uint8_t* const pend = base + sz - 5u;
    while (p < pend) {
        const void* hit = std::memchr(p, 0xE8, static_cast<size_t>(pend - p));
        if (!hit) break;
        const auto* hp = static_cast<const uint8_t*>(hit);
        const uint32_t site_rva = fn_beg + static_cast<uint32_t>(hp - base);
        int32_t rel = 0;
        std::memcpy(&rel, hp + 1, 4);
        const uint32_t tgt = static_cast<uint32_t>(
            static_cast<int64_t>(site_rva) + 5LL + static_cast<int64_t>(rel));
        if (tgt == target_rva) return true;
        p = hp + 1;
    }
    return false;
}

void EnumDirectCallees(const sig_engine::PeView& pe, uint32_t fn_beg, uint32_t fn_end, std::vector<uint32_t>& out) {
    if (fn_end <= fn_beg + 5u || !pe.IsTextRva(fn_beg, fn_end - fn_beg)) return;
    const uint8_t* base = pe.RvaToPtr(fn_beg, fn_end - fn_beg);
    if (!base) return;
    const size_t sz = static_cast<size_t>(fn_end - fn_beg);
    const uint8_t* p = base;
    const uint8_t* const pend = base + sz - 5u;
    while (p < pend) {
        const void* hit = std::memchr(p, 0xE8, static_cast<size_t>(pend - p));
        if (!hit) break;
        const auto* hp = static_cast<const uint8_t*>(hit);
        const uint32_t site_rva = fn_beg + static_cast<uint32_t>(hp - base);
        int32_t rel = 0;
        std::memcpy(&rel, hp + 1, 4);
        const uint32_t tgt = static_cast<uint32_t>(
            static_cast<int64_t>(site_rva) + 5LL + static_cast<int64_t>(rel));
        if (pe.IsTextRva(tgt, 16u)) {
            bool dup = false;
            for (uint32_t v : out) { if (v == tgt) { dup = true; break; } }
            if (!dup) out.push_back(tgt);
        }
        p = hp + 1;
    }
}

void ExtractWaveG2FromAddActionFn(const sig_engine::PeView& pe,
                                  uint32_t act_hit,
                                  uint32_t act_end,
                                  uint32_t act_site_rva,
                                  size_t pat_len,
                                  WaveGExtras& out) {
    if (!act_hit || act_end <= act_hit) return;
    const uint8_t* fb = pe.RvaToPtr(act_hit, act_end - act_hit);
    const size_t fsz = static_cast<size_t>(act_end - act_hit);
    if (!fb) return;

    uint32_t ongoing_fn = 0;
    const size_t rel_start = static_cast<size_t>(act_site_rva - act_hit) + pat_len;
    const size_t rel_lim   = (rel_start + 24u < fsz) ? (rel_start + 24u) : fsz;
    for (size_t k = rel_start; k + 5u <= rel_lim; ++k) {
        if (fb[k] == 0xE8u) {
            int32_t rel = 0;
            std::memcpy(&rel, fb + k + 1, 4);
            const uint32_t cand = static_cast<uint32_t>(
                static_cast<int64_t>(act_hit + k + 5u) + static_cast<int64_t>(rel));
            if (pe.IsTextRva(cand, 16u)) {
                ongoing_fn = cand;
                break;
            }
        }
    }
    uint32_t min_g = 0;
    bool min_ambig = false;
    if (ongoing_fn != 0u) {
        for (size_t k = 0; k + 24u <= fsz; ++k) {
            if (fb[k] == 0x3Bu && fb[k + 1] == 0x3Du && fb[k + 6] == 0x7Du) {
                bool calls_ongoing = false;
                for (size_t m = k + 7u; m + 5u <= k + 24u; ++m) {
                    if (fb[m] == 0xE8u) {
                        int32_t rel = 0;
                        std::memcpy(&rel, fb + m + 1, 4);
                        const uint32_t tgt = static_cast<uint32_t>(
                            static_cast<int64_t>(act_hit + m + 5u) + static_cast<int64_t>(rel));
                        if (tgt == ongoing_fn) { calls_ongoing = true; break; }
                    }
                }
                if (calls_ongoing) {
                    int32_t disp = 0;
                    std::memcpy(&disp, fb + k + 2, 4);
                    const uint32_t g_rva = static_cast<uint32_t>(
                        static_cast<int64_t>(act_hit + k + 6u) + static_cast<int64_t>(disp));
                    if (pe.IsDataRva(g_rva, 4u)) {
                        if (!min_g) min_g = g_rva;
                        else if (min_g != g_rva) min_ambig = true;
                    }
                }
            }
        }
    }
    if (ongoing_fn != 0u && min_g != 0u && !min_ambig) {
        out.act_fn          = act_hit;
        out.act_ongoing_fn  = ongoing_fn;
        out.act_min_score_g = min_g;
    }
}

struct WaveHExtras {
    uint32_t abs_vtbl       = 0;
    uint32_t lship_vtbl     = 0;
    uint32_t hship_vtbl     = 0;
    uint32_t set_cflag_vtbl = 0;
    uint32_t set_cflag_fn   = 0;
    uint32_t clr_cflag_vtbl = 0;
    uint32_t clr_cflag_fn   = 0;
};

struct WaveIExtras {
    uint32_t former_col_vtbl = 0;
    uint32_t is_island_vtbl  = 0;
    uint32_t num_loans_vtbl  = 0;
    uint32_t gov_rank_vtbl   = 0;
    uint32_t norm_hist_vtbl  = 0;
    uint32_t relig_en_vtbl   = 0;
    uint32_t uses_doom_vtbl  = 0;
    uint32_t uses_doom_fn    = 0;
    uint32_t estate_db_g     = 0;
};

struct WaveJExtras {
    uint32_t same_tn_vtbl        = 0;
    uint32_t owner_acc_cult_vtbl = 0;
    uint32_t is_part_hre_vtbl    = 0;
    uint32_t owner_cult_vtbl     = 0;
    uint32_t prov_group_vtbl     = 0;
    uint32_t is_rev_vtbl         = 0;
};

struct WaveKExtras {
    uint32_t power_upkeep_fn         = 0;
    uint32_t power_upkeep_base_fn    = 0;
    uint32_t max_free_dip_ldr_fn     = 0;
    uint32_t cmod_has_mod_fn         = 0;
    uint32_t leader_upkeep_cost_g    = 0;
    uint32_t upd_tot_dev_fn          = 0;
    uint32_t upd_tot_dev_chk_fn      = 0;
    uint32_t calc_tot_dev_fn         = 0;
    uint32_t dev_cap_g               = 0;
    uint32_t upd_tot_dev_e2c_fn      = 0;
    uint32_t upd_tot_dev_e34_fn      = 0;
    uint32_t e34_min_g               = 0;
    uint32_t e34_max_g               = 0;
    uint32_t rk_dev_mod_fn           = 0;
    uint32_t mod_def_table_g         = 0;
    uint32_t upd_pp_fn               = 0;
    uint32_t non_sov_subj_holds_vtbl = 0;
};

struct WaveLExtras {
    uint32_t ctry_check_rand_ev_fn        = 0;
    uint32_t date_get_doy_fn              = 0;
    uint32_t ctry_add_mod_list_fn         = 0;
    uint32_t trig_is_home_owner_area_vtbl = 0;
    uint32_t trig_is_core_vtbl            = 0;
    uint32_t trig_development_vtbl        = 0;
    uint32_t trig_has_opinion_vtbl        = 0;
    uint32_t token_to_str_fn              = 0;
    uint32_t upd_coal_targets_fn          = 0;
    uint32_t coal_fbk_b60b80_fn           = 0;
    uint32_t vec_push_ptr_cc220_fn        = 0;
    uint32_t calc_diplo_rel_slots_fn      = 0;
    uint32_t counts_towards_rel_limit_fn  = 0;
    uint32_t upd_active_countries_fn      = 0;
    uint32_t ai_build_buildings_fn        = 0;
    uint32_t count_prov_buildings_fn      = 0;
    uint32_t clist_push_tag_fn            = 0;
    uint32_t prov_calc_s26_fn             = 0;
    uint32_t prov_calc_s33_fn             = 0;
    uint32_t s33_a07320_fn                = 0;
};

struct WaveMExtras {
    uint32_t set_army_trad_fn        = 0;
    uint32_t set_navy_trad_fn        = 0;
    uint32_t daily_flush_site        = 0;
    uint32_t daily_reason_str        = 0;
    uint32_t cached_data_upd_fn      = 0;
    uint32_t off_ctry_rk_dirty       = 0;
    uint32_t off_ctry_rk_reason      = 0;
    uint32_t off_ctry_cached_data    = 0;
    uint32_t off_smod_army_trad      = 0;
    uint32_t off_smod_navy_trad      = 0;
    uint32_t rk_border_div_start     = 0;
    uint32_t rk_border_div_exit      = 0;
    uint32_t rk_zero_1c38_start      = 0;
    uint32_t rk_zero_1c38_exit       = 0;
    uint32_t rk_zero_2060_start      = 0;
    uint32_t rk_zero_2060_exit       = 0;
    uint32_t add_border_prov_fn      = 0;
    uint32_t eff_resolve_et_fn       = 0;
    uint32_t g_et_names              = 0;
    uint32_t g_et_empty_str          = 0;
    uint32_t vtbl_save_et_eff        = 0;
    uint32_t fn_save_et_scope        = 0;
    uint32_t vtbl_rem_bldg_eff       = 0;
    uint32_t fn_rem_bldg_eff         = 0;
    uint32_t rel_has_alliance_fn     = 0;
    uint32_t diplo_mon_agreements_fn = 0;
    uint32_t fn_trig_is_part_hre     = 0;
    uint32_t fn_trig_culture         = 0;
};

struct WaveNExtras {
    uint32_t vtbl_sel_ev_opt_slot    = 0;
    uint32_t fn_sel_ev_opt           = 0;
    uint32_t str_evopt_rk_reason     = 0;
    uint32_t fn_resolve_ev_handle    = 0;
    uint32_t vtbl_trig_is_neighbor   = 0;
    uint32_t vtbl_trig_dynasty       = 0;
    uint32_t fn_trig_dynasty         = 0;
    uint32_t fn_ruler_has_dynasty    = 0;
    uint32_t fn_get_valid_cbs        = 0;
    uint32_t fn_get_db_1f9210        = 0;
    uint32_t fn_vec_push_tag_dfde0   = 0;
    uint32_t fn_rebel_short_circuit  = 0;
    uint32_t fn_calc_total_unrest    = 0;
    uint32_t fn_rebel_add_a85650     = 0;
    uint32_t fn_hre_emperor_access   = 0;
    uint32_t fn_has_mil_acc_overlord = 0;
    uint32_t fn_calc_unit_type_str   = 0;
    uint32_t fn_get_last_core_act    = 0;
    uint32_t fn_prov_calc_s27        = 0;
    uint32_t fn_border_stamp_rebuild = 0;
    uint32_t fn_calc_ae              = 0;
    uint32_t g_ae_cache_ets          = 0;
};

void ResolveWaveEAndGExtras(const sig_engine::PeView& pe,
                            const std::vector<uint32_t>& sym_rvas,
                            bool is_live_relocated,
                            uint32_t& out_we_fn,
                            uint32_t& out_we_vtbl,
                            WaveGExtras& out_wg,
                            WaveHExtras& out_wh,
                            WaveIExtras& out_wi,
                            WaveJExtras& out_wj,
                            WaveKExtras& out_wk,
                            WaveLExtras& out_wl,
                            WaveMExtras& out_wm,
                            WaveNExtras& out_wn,
                            uint32_t& out_aw_rescued) {
    out_we_fn      = 0;
    out_we_vtbl    = 0;
    out_aw_rescued = 0;
    out_wg      = WaveGExtras{};
    out_wh      = WaveHExtras{};
    out_wi      = WaveIExtras{};
    out_wj      = WaveJExtras{};
    out_wk      = WaveKExtras{};
    out_wl      = WaveLExtras{};
    out_wm      = WaveMExtras{};
    out_wn      = WaveNExtras{};
    if (!pe.text.ptr || !pe.rdata.ptr) return;

    const size_t tsz = pe.text.SpanSize();
    const size_t rsz = pe.rdata.SpanSize();
    if (tsz < 64u || rsz < 0x80u) return;

    static constexpr uint8_t kPatAbsolutism[] = {
        0xB8, 0xD3, 0x4D, 0x62, 0x10, 0xF7, 0x69, 0x4C,
        0xC1, 0xFA, 0x06, 0x8B, 0xC2, 0xC1, 0xE8, 0x1F,
        0x03, 0xD0, 0x41, 0x3B, 0xD1
    };
    static constexpr uint8_t kPatUsesDoomHelper[] = {
        0x80, 0xB9, 0xA7, 0x28, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xD9, 0x75, 0x3C,
        0x48, 0x8B, 0x81, 0x30, 0x0F, 0x00, 0x00, 0x80, 0xB8, 0x89, 0x05, 0x00, 0x00, 0x00
    };
    static constexpr uint8_t kPatIsIsland[] = {
        0x48, 0x8B, 0x44, 0x0A, 0x28, 0x0F, 0xB6, 0x88, 0x2A, 0x02, 0x00, 0x00,
        0x80, 0xE1, 0x01, 0x3A, 0x4B, 0x68
    };
    static constexpr uint8_t kPatNumLoans[] = {
        0x48, 0x8B, 0x89, 0xE8, 0x0D, 0x00, 0x00, 0x48, 0x85, 0xC9, 0x74, 0x1B,
        0x0F, 0x1F, 0x00, 0x48, 0x8B, 0x01, 0x8D, 0x53, 0x01, 0x80, 0x78, 0x27,
        0x00, 0x0F, 0x45, 0xD3, 0x48, 0x8B, 0x49, 0x10
    };
    static constexpr uint8_t kPatGovRank[] = {
        0x41, 0x8B, 0x41, 0x68, 0x48, 0x8B, 0x14, 0xD1, 0x39, 0x82, 0x60, 0x28,
        0x00, 0x00, 0x7C, 0x03, 0xB0, 0x01, 0xC3
    };
    static constexpr uint8_t kPatNormalHist[] = {
        0x80, 0xBA, 0x89, 0x74, 0x00, 0x00, 0x00, 0x74, 0x0E, 0x32, 0xC0, 0x38,
        0x41, 0x68, 0x0F, 0x94, 0xC0
    };
    static constexpr uint8_t kPatSameTradeNode[] = {
        0x48, 0x8B, 0x83, 0xE8, 0x00, 0x00, 0x00, 0x48, 0x39, 0x87, 0xE8, 0x00,
        0x00, 0x00, 0x0F, 0x94, 0xC0
    };
    static constexpr uint8_t kPatOwnerAccCult1[] = {
        0x49, 0x8B, 0x80, 0x68, 0x04, 0x00, 0x00, 0x48, 0xC1, 0xE8, 0x20, 0x48,
        0x0F, 0xBF, 0xD0
    };
    static constexpr uint8_t kPatOwnerAccCult2[] = {
        0x49, 0x8B, 0x90, 0x40, 0x04, 0x00, 0x00, 0xE8
    };
    static constexpr uint8_t kPatIsPartOfHRE[] = {
        0x41, 0x0F, 0xB6, 0x84, 0x10, 0x58, 0x09, 0x00, 0x00, 0xC0, 0xE8, 0x05,
        0x24, 0x01, 0x3A, 0x41, 0x68
    };
    static constexpr uint8_t kPatOwnerCult[] = {
        0x48, 0x8B, 0x88, 0x28, 0x12, 0x00, 0x00, 0x49, 0x39, 0x88, 0x40, 0x04,
        0x00, 0x00, 0x0F, 0x94, 0xC0, 0x3A, 0x43, 0x68, 0x0F, 0x94
    };
    static constexpr uint8_t kPatProvGroupVec[] = {
        0x49, 0x8B, 0x91, 0x68, 0x05, 0x00, 0x00, 0x48, 0x8B, 0xCA, 0x48, 0x3B, 0xCA
    };
    static constexpr uint8_t kPatIsRevCmp[] = { 0x3A, 0x43, 0x68, 0x0F, 0x94, 0xC0 };
    static constexpr uint8_t kPatIsRevH1[]  = { 0x48, 0x8B, 0x99, 0x20, 0x14, 0x00, 0x00 };
    static constexpr uint8_t kPatIsRevH2[]  = { 0x48, 0x8B, 0x99, 0x38, 0x02, 0x00, 0x00 };
    static constexpr uint8_t kPatNonSovSubj1[] = {
        0x48, 0x8B, 0x83, 0x68, 0x04, 0x00, 0x00, 0x48, 0xC1, 0xE8, 0x20, 0x48,
        0xC1, 0xE9, 0x20, 0x66, 0x3B, 0xC1, 0x74, 0x26
    };
    static constexpr uint8_t kPatNonSovSubj2[] = {
        0x48, 0x8B, 0x80, 0xF0, 0x18, 0x00, 0x00, 0x48, 0xC1, 0xE8, 0x20, 0x66, 0x3B, 0xC1
    };
    static constexpr uint8_t kPatIsHomeOwnerArea[] = {
        0x48, 0x8B, 0x88, 0xB0, 0x14, 0x00, 0x00, 0x48, 0x8B, 0x81, 0x40, 0x03,
        0x00, 0x00, 0x49, 0x39, 0x80, 0x40, 0x03, 0x00
    };
    static constexpr uint8_t kPatIsCore[] = {
        0x80, 0x79, 0x4F, 0x00, 0x74, 0x53, 0x48, 0x8B, 0x97, 0x98, 0x04, 0x00,
        0x00, 0x48, 0x8B, 0x87, 0x90, 0x04, 0x00, 0x00, 0x4C, 0x8B, 0x41, 0x48
    };
    static constexpr uint8_t kPatDevelopment[] = {
        0x45, 0x33, 0xC9, 0x41, 0xB0, 0x01, 0x48, 0x8D, 0x95, 0xC8, 0x00, 0x00,
        0x00, 0x48, 0x8B, 0xC8, 0xE8
    };
    static constexpr uint8_t kPatHasOpinion[] = {
        0x48, 0x8B, 0xB8, 0x80, 0x23, 0x00, 0x00, 0x48, 0x8B, 0x88, 0x88, 0x23,
        0x00, 0x00, 0x48, 0x2B, 0xCF, 0x48, 0xD1, 0xF9, 0x41, 0x0F, 0xBF, 0xC0
    };
    static constexpr uint8_t kPatIsNeighborOf[] = {
        0x49, 0x8B, 0x80, 0x10, 0x15, 0x00, 0x00, 0x0F, 0xB6, 0x44, 0xD0, 0x46, 0xD0, 0xE8, 0x24, 0x01
    };
    static constexpr uint8_t kPatDynastyRoman[] = {
        0xB9, 0x09, 0xA0, 0x00, 0x00, 0x44, 0x0F, 0xA3, 0xC1
    };
    static constexpr uint8_t kPatUsesDoomCmp[] = { 0x3A, 0x47, 0x68 };
    static constexpr uint8_t kPatSaveEtExec[] = {
        0x48, 0x8B, 0xC2, 0x4C, 0x8B, 0xC2, 0x0F, 0xB7, 0x51, 0x38, 0x48, 0x8B, 0xC8, 0xE9
    };
    static constexpr uint8_t kPatRemBldgBody[] = {
        0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9, 0x48, 0x63, 0x42, 0x28, 0x85, 0xC0, 0x0F, 0x85
    };
    static constexpr uint8_t kPatRemBldgCall[] = {
        0xC6, 0x44, 0x24, 0x20, 0x01, 0x45, 0x33, 0xC9, 0x48, 0x8B, 0x57, 0x38, 0xE8
    };

    uint64_t eff_dtor_va = 0ULL;
    const uint32_t rva_vtbl_rem_cm = (SYM_RVA_Vtbl_RemCtryModEff < sym_rvas.size()) ? sym_rvas[SYM_RVA_Vtbl_RemCtryModEff] : 0u;
    if (rva_vtbl_rem_cm != 0u && pe.IsRdataRva(rva_vtbl_rem_cm, 8u)) {
        if (const auto* ep = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(rva_vtbl_rem_cm, 8u))) {
            eff_dtor_va = *ep;
        }
    }
    uint64_t trig_s0_va = 0ULL;
    const uint32_t rva_vtbl_tag = (SYM_RVA_Vtbl_TrigTag < sym_rvas.size()) ? sym_rvas[SYM_RVA_Vtbl_TrigTag] : 0u;
    if (rva_vtbl_tag != 0u && pe.IsRdataRva(rva_vtbl_tag, 8u)) {
        if (const auto* tp = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(rva_vtbl_tag, 8u))) {
            trig_s0_va = *tp;
        }
    }

    struct TrigVtblSliceCtx {
        const sig_engine::PeView* pe = nullptr;
        size_t qi_beg = 0;
        size_t qi_end = 0;
        size_t qcnt   = 0;
        size_t tsz    = 0;
        uint64_t eff_dtor_va = 0;
        uint64_t trig_s0_va  = 0;
        uint32_t abs_vtbl = 0, is_island_vtbl = 0, num_loans_vtbl = 0, gov_rank_vtbl = 0, norm_hist_vtbl = 0;
        uint32_t uses_doom_vtbl = 0, uses_doom_fn = 0;
        uint32_t same_tn_vtbl = 0, owner_acc_cult_vtbl = 0, is_part_hre_vtbl = 0, owner_cult_vtbl = 0, is_rev_vtbl = 0;
        uint32_t non_sov_subj_holds_vtbl = 0;
        uint32_t trig_is_home_owner_area_vtbl = 0, trig_is_core_vtbl = 0, trig_development_vtbl = 0, trig_has_opinion_vtbl = 0;
        uint32_t vtbl_save_et_eff = 0, fn_save_et_scope = 0, vtbl_rem_bldg_eff = 0, fn_rem_bldg_eff = 0;
        uint32_t vtbl_trig_is_neighbor = 0, vtbl_trig_dynasty = 0, fn_trig_dynasty = 0, fn_ruler_has_dynasty = 0;
        bool abs_amb = false, wis_amb = false, wnl_amb = false, wgr_amb = false, wnh_amb = false, wud_amb = false;
        bool wj_tn_amb = false, wj_ac_amb = false, wj_hre_amb = false, wj_oc_amb = false, wj_rev_amb = false;
        bool wk_nssh_amb = false, wl_hoa_amb = false, wl_core_amb = false, wl_dev_amb = false, wl_op_amb = false;
        bool wm_save_et_amb = false, wm_rem_bldg_amb = false, wn_nb_amb = false, wn_dyn_amb = false;
    };
    auto run_trig_vtbl_slice = [](TrigVtblSliceCtx& ctx) {
        const sig_engine::PeView& pe = *ctx.pe;
        const uint64_t pb = pe.ptr_base;
        const auto* qp = reinterpret_cast<const uint64_t*>(pe.rdata.ptr);
        const uint32_t t_va_lo = pe.text.va;
        const uint32_t t_va_hi = pe.text.va + static_cast<uint32_t>(ctx.tsz);
        auto is_text_va = [&](uint64_t va) noexcept -> bool {
            if (va < pb) return false;
            const uint64_t r = va - pb;
            return r >= t_va_lo && r < t_va_hi;
        };
        auto check_s13_eq_s14 = [&](size_t base_idx) noexcept -> bool {
            if (base_idx + 14u >= ctx.qcnt) return false;
            const uint64_t s13 = qp[base_idx + 13u];
            const uint64_t s14 = qp[base_idx + 14u];
            return s13 != 0ULL && s13 == s14 && is_text_va(s13);
        };
        for (size_t qi = ctx.qi_beg; qi < ctx.qi_end; ++qi) {
            const uint64_t v = qp[qi];
            if (v < pb || (v - pb) >= pe.size_of_image) continue;
            if (!is_text_va(v)) continue;

            if (qi >= 15u && ctx.eff_dtor_va != 0ULL && qp[qi - 15u] == ctx.eff_dtor_va) {
                const uint32_t s15_rva = static_cast<uint32_t>(v - pb);
                if (pe.IsTextRva(s15_rva, 0x20u)) {
                    const uint8_t* f15 = pe.RvaToPtr(s15_rva, 0x20u);
                    if (f15 && f15[0] == 0x48u) {
                        if (std::memcmp(f15, kPatSaveEtExec, sizeof(kPatSaveEtExec)) == 0) {
                            const uint32_t br = pe.rdata.va + static_cast<uint32_t>((qi - 15u) * 8u);
                            int32_t rel_et = 0;
                            std::memcpy(&rel_et, f15 + 14u, 4);
                            const uint32_t tgt_et = static_cast<uint32_t>(static_cast<int64_t>(s15_rva + 18u) + static_cast<int64_t>(rel_et));
                            if (pe.IsTextRva(tgt_et, 16u)) {
                                if (!ctx.vtbl_save_et_eff) { ctx.vtbl_save_et_eff = br; ctx.fn_save_et_scope = tgt_et; }
                                else if (ctx.vtbl_save_et_eff != br) ctx.wm_save_et_amb = true;
                            }
                        } else if (pe.IsTextRva(s15_rva, 0x360u)) {
                            const uint8_t* fbig = pe.RvaToPtr(s15_rva, 0x360u);
                            if (fbig && std::memcmp(fbig + 0x1Fu, kPatRemBldgBody, sizeof(kPatRemBldgBody)) == 0 &&
                                ContainsBytes(fbig + 0x2E0u, 0x80u, kPatRemBldgCall, sizeof(kPatRemBldgCall))) {
                                const uint32_t br = pe.rdata.va + static_cast<uint32_t>((qi - 15u) * 8u);
                                if (!ctx.vtbl_rem_bldg_eff) { ctx.vtbl_rem_bldg_eff = br; ctx.fn_rem_bldg_eff = s15_rva; }
                                else if (ctx.vtbl_rem_bldg_eff != br) ctx.wm_rem_bldg_amb = true;
                            }
                        }
                    }
                }
            }

            const size_t bi = qi - 6u;
            const bool is_s13_eq_s14 = check_s13_eq_s14(bi) && is_text_va(qp[bi]);
            if (!is_s13_eq_s14 && ctx.trig_s0_va != 0ULL && qp[bi] == ctx.trig_s0_va) {
                const uint32_t s6_rva = static_cast<uint32_t>(v - pb);
                uint32_t fb_beg = 0, fb_end = 0;
                if (pe.LookupFunction(s6_rva, fb_beg, fb_end) && fb_beg == s6_rva && fb_end > fb_beg) {
                    const size_t fsz = static_cast<size_t>(fb_end - fb_beg);
                    if (fsz <= 0x1000u && s6_rva + fsz <= t_va_hi) {
                        const uint8_t* fb = pe.RvaToPtr(s6_rva, fsz);
                        if (fb && ContainsBytesAnchored(fb, fsz, kPatIsNeighborOf, sizeof(kPatIsNeighborOf), 11u)) {
                            const uint32_t br = pe.rdata.va + static_cast<uint32_t>(bi * 8u);
                            if (!ctx.vtbl_trig_is_neighbor) ctx.vtbl_trig_is_neighbor = br;
                            else if (ctx.vtbl_trig_is_neighbor != br) ctx.wn_nb_amb = true;
                        }
                    }
                }
                continue;
            }
            if (!is_s13_eq_s14) continue;

            const uint32_t s6_rva = static_cast<uint32_t>(v - pb);
            uint32_t fb_beg = 0, fb_end = 0;
            size_t fsz = 0x60u;
            if (pe.LookupFunction(s6_rva, fb_beg, fb_end) && fb_beg == s6_rva && fb_end > fb_beg) {
                fsz = static_cast<size_t>(fb_end - fb_beg);
            }
            if (fsz > 0x2000u || s6_rva + fsz > t_va_hi) continue;
            const uint8_t* fb = pe.RvaToPtr(s6_rva, fsz);
            if (!fb) continue;
            const uint32_t br = pe.rdata.va + static_cast<uint32_t>(bi * 8u);
            if (ContainsBytesAnchored(fb, fsz, kPatAbsolutism, sizeof(kPatAbsolutism), 1u)) {
                if (!ctx.abs_vtbl) ctx.abs_vtbl = br; else if (ctx.abs_vtbl != br) ctx.abs_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatIsIsland, sizeof(kPatIsIsland), 13u)) {
                if (!ctx.is_island_vtbl) ctx.is_island_vtbl = br; else if (ctx.is_island_vtbl != br) ctx.wis_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatNumLoans, sizeof(kPatNumLoans), 27u)) {
                if (!ctx.num_loans_vtbl) ctx.num_loans_vtbl = br; else if (ctx.num_loans_vtbl != br) ctx.wnl_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatGovRank, sizeof(kPatGovRank), 7u)) {
                if (!ctx.gov_rank_vtbl) ctx.gov_rank_vtbl = br; else if (ctx.gov_rank_vtbl != br) ctx.wgr_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatNormalHist, sizeof(kPatNormalHist), 15u)) {
                if (!ctx.norm_hist_vtbl) ctx.norm_hist_vtbl = br; else if (ctx.norm_hist_vtbl != br) ctx.wnh_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatSameTradeNode, sizeof(kPatSameTradeNode), 14u)) {
                if (!ctx.same_tn_vtbl) ctx.same_tn_vtbl = br; else if (ctx.same_tn_vtbl != br) ctx.wj_tn_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatOwnerAccCult1, sizeof(kPatOwnerAccCult1), 13u) &&
                       ContainsBytes(fb, fsz, kPatOwnerAccCult2, sizeof(kPatOwnerAccCult2))) {
                if (!ctx.owner_acc_cult_vtbl) ctx.owner_acc_cult_vtbl = br; else if (ctx.owner_acc_cult_vtbl != br) ctx.wj_ac_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatIsPartOfHRE, sizeof(kPatIsPartOfHRE), 5u)) {
                if (!ctx.is_part_hre_vtbl) ctx.is_part_hre_vtbl = br; else if (ctx.is_part_hre_vtbl != br) ctx.wj_hre_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatOwnerCult, sizeof(kPatOwnerCult), 15u)) {
                if (!ctx.owner_cult_vtbl) ctx.owner_cult_vtbl = br; else if (ctx.owner_cult_vtbl != br) ctx.wj_oc_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatNonSovSubj1, sizeof(kPatNonSovSubj1), 19u) &&
                       ContainsBytes(fb, fsz, kPatNonSovSubj2, sizeof(kPatNonSovSubj2))) {
                if (!ctx.non_sov_subj_holds_vtbl) ctx.non_sov_subj_holds_vtbl = br; else if (ctx.non_sov_subj_holds_vtbl != br) ctx.wk_nssh_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatIsHomeOwnerArea, sizeof(kPatIsHomeOwnerArea), 3u)) {
                if (!ctx.trig_is_home_owner_area_vtbl) ctx.trig_is_home_owner_area_vtbl = br; else if (ctx.trig_is_home_owner_area_vtbl != br) ctx.wl_hoa_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatIsCore, sizeof(kPatIsCore), 2u)) {
                if (!ctx.trig_is_core_vtbl) ctx.trig_is_core_vtbl = br; else if (ctx.trig_is_core_vtbl != br) ctx.wl_core_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatDevelopment, sizeof(kPatDevelopment), 9u)) {
                if (!ctx.trig_development_vtbl) ctx.trig_development_vtbl = br; else if (ctx.trig_development_vtbl != br) ctx.wl_dev_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatHasOpinion, sizeof(kPatHasOpinion), 20u)) {
                if (!ctx.trig_has_opinion_vtbl) ctx.trig_has_opinion_vtbl = br; else if (ctx.trig_has_opinion_vtbl != br) ctx.wl_op_amb = true;
            } else if (ContainsBytesAnchored(fb, fsz, kPatDynastyRoman, sizeof(kPatDynastyRoman), 2u)) {
                if (!ctx.vtbl_trig_dynasty) {
                    ctx.vtbl_trig_dynasty = br;
                    ctx.fn_trig_dynasty   = s6_rva;
                    static constexpr uint8_t kPatRulerDyn[] = { 0x48, 0x8B, 0xB9, 0x80, 0x12, 0x00, 0x00, 0x48, 0x8B, 0xCF, 0xE8 };
                    for (size_t dk = 0; dk + sizeof(kPatRulerDyn) + 4u <= fsz; ++dk) {
                        if (fb[dk] == 0x48u && std::memcmp(fb + dk, kPatRulerDyn, sizeof(kPatRulerDyn)) == 0) {
                            int32_t drel = 0;
                            std::memcpy(&drel, fb + dk + sizeof(kPatRulerDyn), 4);
                            const uint32_t dtgt = static_cast<uint32_t>(
                                static_cast<int64_t>(s6_rva + dk + sizeof(kPatRulerDyn) + 4u) + static_cast<int64_t>(drel));
                            if (pe.IsTextRva(dtgt, 16u)) ctx.fn_ruler_has_dynasty = dtgt;
                            break;
                        }
                    }
                } else if (ctx.vtbl_trig_dynasty != br) {
                    ctx.wn_dyn_amb = true;
                }
            } else if (fsz >= 0x40u && ContainsBytesAnchored(fb, fsz, kPatIsRevCmp, sizeof(kPatIsRevCmp), 4u)) {
                for (size_t k = 5u; k + sizeof(kPatIsRevCmp) <= fsz; ++k) {
                    if (fb[k] == 0x3Au && std::memcmp(fb + k, kPatIsRevCmp, sizeof(kPatIsRevCmp)) == 0 && fb[k - 5u] == 0xE8u) {
                        int32_t rel = 0;
                        std::memcpy(&rel, fb + k - 4u, 4);
                        const uint32_t tgt = static_cast<uint32_t>(
                            static_cast<int64_t>(s6_rva + static_cast<uint32_t>(k)) + static_cast<int64_t>(rel));
                        if (pe.IsTextRva(tgt, 0x60u)) {
                            const uint8_t* tf = pe.RvaToPtr(tgt, 0x60u);
                            if (tf && ContainsBytes(tf, 0x60u, kPatIsRevH1, sizeof(kPatIsRevH1))) {
                                for (size_t j = 0u; j + 5u <= 0x60u; ++j) {
                                    if (tf[j] == 0xE9u) {
                                        int32_t jrel = 0;
                                        std::memcpy(&jrel, tf + j + 1u, 4);
                                        const uint32_t jtgt = static_cast<uint32_t>(
                                            static_cast<int64_t>(tgt + static_cast<uint32_t>(j) + 5u) + static_cast<int64_t>(jrel));
                                        if (pe.IsTextRva(jtgt, 0x20u)) {
                                            const uint8_t* jf = pe.RvaToPtr(jtgt, 0x20u);
                                            if (jf && ContainsBytes(jf, 0x20u, kPatIsRevH2, sizeof(kPatIsRevH2))) {
                                                if (!ctx.is_rev_vtbl) ctx.is_rev_vtbl = br;
                                                else if (ctx.is_rev_vtbl != br) ctx.wj_rev_amb = true;
                                                break;
                                            }
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }
                }
            } else if (fsz >= 0x100u && ContainsBytes(fb, fsz, kPatUsesDoomCmp, sizeof(kPatUsesDoomCmp))) {
                for (size_t k = 5u; k + sizeof(kPatUsesDoomCmp) <= fsz; ++k) {
                    if (fb[k] == 0x3Au && fb[k + 1u] == 0x47u && fb[k + 2u] == 0x68u && fb[k - 5u] == 0xE8u) {
                        int32_t rel = 0;
                        std::memcpy(&rel, fb + k - 4u, 4);
                        const uint32_t tgt = static_cast<uint32_t>(
                            static_cast<int64_t>(s6_rva + static_cast<uint32_t>(k)) + static_cast<int64_t>(rel));
                        if (pe.IsTextRva(tgt, 0x40u)) {
                            const uint8_t* tf = pe.RvaToPtr(tgt, 0x40u);
                            if (tf && ContainsBytes(tf, 0x40u, kPatUsesDoomHelper, sizeof(kPatUsesDoomHelper))) {
                                if (!ctx.uses_doom_vtbl) { ctx.uses_doom_vtbl = br; ctx.uses_doom_fn = tgt; }
                                else if (ctx.uses_doom_vtbl != br) ctx.wud_amb = true;
                                break;
                            }
                        }
                    }
                }
            }
        }
    };

    const size_t qcnt_all = rsz / 8u;
    const size_t qmid = 6u + (qcnt_all > 6u ? (qcnt_all - 6u) / 2u : 0u);
    TrigVtblSliceCtx tv_ctx[2]{};
    tv_ctx[0].pe = &pe; tv_ctx[0].qi_beg = 6u;   tv_ctx[0].qi_end = qmid;     tv_ctx[0].qcnt = qcnt_all; tv_ctx[0].tsz = tsz; tv_ctx[0].eff_dtor_va = eff_dtor_va; tv_ctx[0].trig_s0_va = trig_s0_va;
    tv_ctx[1].pe = &pe; tv_ctx[1].qi_beg = qmid; tv_ctx[1].qi_end = qcnt_all; tv_ctx[1].qcnt = qcnt_all; tv_ctx[1].tsz = tsz; tv_ctx[1].eff_dtor_va = eff_dtor_va; tv_ctx[1].trig_s0_va = trig_s0_va;

    struct TvThunk {
        decltype(run_trig_vtbl_slice)* fn;
        TrigVtblSliceCtx* ctx;
        static DWORD WINAPI Entry(LPVOID p) {
            auto* t = static_cast<TvThunk*>(p);
            (*t->fn)(*t->ctx);
            return 0;
        }
    };
    TvThunk tv_thunks[2] = { { &run_trig_vtbl_slice, &tv_ctx[0] }, { &run_trig_vtbl_slice, &tv_ctx[1] } };
    HANDLE tv_handles[2] = { nullptr, nullptr };
    if (!is_live_relocated && qcnt_all > 64u) {
        tv_handles[0] = CreateThread(nullptr, 0, &TvThunk::Entry, &tv_thunks[0], 0, nullptr);
        tv_handles[1] = CreateThread(nullptr, 0, &TvThunk::Entry, &tv_thunks[1], 0, nullptr);
    }

    static constexpr uint8_t kPatLeaf[] = {
        0x48, 0x8B, 0x99, 0xF8, 0x00, 0x00, 0x00,
        0x48, 0x85, 0xDB, 0x74, 0x45,
        0x44, 0x8B, 0x03, 0x41, 0x8B, 0xC0,
        0xC1, 0xE8, 0x1F, 0x41, 0x8B, 0xD0, 0xF7, 0xD2
    };
    static constexpr uint8_t kPatAiBuildBldgs[] = {
        0x4D, 0x8B, 0x96, 0xE8, 0x00, 0x00, 0x00,
        0x4D, 0x8B, 0x8A, 0xF0, 0x00, 0x00, 0x00,
        0x4D, 0x8B, 0x82, 0xF8, 0x00, 0x00, 0x00,
        0x4D, 0x2B, 0xC1, 0x49, 0xC1, 0xF8, 0x05
    };
    uint32_t leaf_fn = 0;
    bool leaf_ambig = false;
    uint32_t wl_aibld_fn = 0;
    bool wl_aibld_amb = false;
    {
        const uint8_t* p = pe.text.ptr + 3;
        const uint8_t* const pend = pe.text.ptr + tsz - (sizeof(kPatLeaf) - 3);
        while (p < pend) {
            const void* hit = std::memchr(p, 0xF8, static_cast<size_t>(pend - p));
            if (!hit) break;
            const size_t hit_off = static_cast<size_t>(static_cast<const uint8_t*>(hit) - pe.text.ptr);
            const size_t off = hit_off - 3u;
            if (std::memcmp(pe.text.ptr + off, kPatLeaf, sizeof(kPatLeaf)) == 0) {
                const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                if (fn) {
                    if (!leaf_fn) leaf_fn = fn;
                    else if (leaf_fn != fn) leaf_ambig = true;
                }
            } else if (hit_off >= 17u && hit_off - 17u + sizeof(kPatAiBuildBldgs) <= tsz &&
                       std::memcmp(pe.text.ptr + (hit_off - 17u), kPatAiBuildBldgs, sizeof(kPatAiBuildBldgs)) == 0) {
                const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(hit_off - 17u));
                if (fn) {
                    if (!wl_aibld_fn) wl_aibld_fn = fn;
                    else if (wl_aibld_fn != fn) wl_aibld_amb = true;
                }
            }
            p = static_cast<const uint8_t*>(hit) + 1;
        }
    }
    if (leaf_ambig) leaf_fn = 0;
    if (leaf_fn == 0u && !leaf_ambig) {
        bool used_fb = false;
        const uint32_t rescued = sig_engine::FindUniqueAutoWildcard(
            pe, kPatLeaf, sizeof(kPatLeaf), nullptr, &used_fb,
            sig_engine::AutoWildcardScanMode::PrimaryFnRva);
        if (rescued != 0u) {
            leaf_fn = rescued;
            if (used_fb) ++out_aw_rescued;
        }
    }
    if (!wl_aibld_amb && wl_aibld_fn == 0u) {
        bool used_fb = false;
        const uint32_t rescued = sig_engine::FindUniqueAutoWildcard(
            pe, kPatAiBuildBldgs, sizeof(kPatAiBuildBldgs), nullptr, &used_fb,
            sig_engine::AutoWildcardScanMode::PrimaryFnRva);
        if (rescued != 0u) {
            wl_aibld_fn = rescued;
            if (used_fb) ++out_aw_rescued;
        }
    }
    if (!wl_aibld_amb) out_wl.ai_build_buildings_fn = wl_aibld_fn;

    if (SYM_kProbeCtryUpdEstates < sym_rvas.size() && sym_rvas[SYM_kProbeCtryUpdEstates] != 0u) {
        uint32_t ub = 0, ue = 0;
        if (pe.LookupFunction(sym_rvas[SYM_kProbeCtryUpdEstates], ub, ue) && ue > ub + 16u) {
            const uint8_t* fb = pe.RvaToPtr(ub, ue - ub);
            const size_t fsz = static_cast<size_t>(ue - ub);
            static constexpr uint8_t kPatEstateDb[] = { 0x41, 0xBD, 0x01, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x0D };
            if (fb && fsz > sizeof(kPatEstateDb) + 4u) {
                for (size_t k = 0; k + sizeof(kPatEstateDb) + 4u <= fsz; ++k) {
                    if (fb[k] == 0x41u && std::memcmp(fb + k, kPatEstateDb, sizeof(kPatEstateDb)) == 0) {
                        int32_t disp = 0;
                        std::memcpy(&disp, fb + k + sizeof(kPatEstateDb), 4);
                        const uint32_t grva = static_cast<uint32_t>(
                            static_cast<int64_t>(ub + k + sizeof(kPatEstateDb) + 4u) + static_cast<int64_t>(disp));
                        if (pe.IsDataRva(grva, 8u)) {
                            out_wi.estate_db_g = grva;
                            break;
                        }
                    }
                }
            }
        }
    }

    if (SYM_RVA_Fn_CalcStrMaxFL < sym_rvas.size()) {
        out_wg.str_maxfl_fn = sym_rvas[SYM_RVA_Fn_CalcStrMaxFL];
    }

    const uint32_t rva_get_overlord = (SYM_RVA_GetOverlord < sym_rvas.size()) ? sym_rvas[SYM_RVA_GetOverlord] : 0u;
    const uint32_t rva_base_ws      = (SYM_kHookCalcBaseWarScore < sym_rvas.size()) ? sym_rvas[SYM_kHookCalcBaseWarScore] : 0u;
    const uint32_t rva_date_year    = (SYM_RVA_GetDateYear < sym_rvas.size()) ? sym_rvas[SYM_RVA_GetDateYear] : 0u;
    const uint32_t rva_prov_dist    = (SYM_RVA_Fn_ProvDist < sym_rvas.size()) ? sym_rvas[SYM_RVA_Fn_ProvDist] : 0u;
    const uint32_t rva_in_range     = (SYM_kHookIsProvInRange < sym_rvas.size()) ? sym_rvas[SYM_kHookIsProvInRange] : 0u;
    const uint32_t rva_aifm         = (SYM_kProbeAiForeignMin < sym_rvas.size()) ? sym_rvas[SYM_kProbeAiForeignMin] : 0u;
    const uint32_t rva_d18          = (SYM_RVA_Fn_CtryD18Query < sym_rvas.size()) ? sym_rvas[SYM_RVA_Fn_CtryD18Query] : 0u;
    const uint32_t rva_flags_set    = (SYM_kHookFlagsSet       < sym_rvas.size()) ? sym_rvas[SYM_kHookFlagsSet]       : 0u;
    const uint32_t rva_flags_clr    = (SYM_kHookFlagsClear     < sym_rvas.size()) ? sym_rvas[SYM_kHookFlagsClear]     : 0u;
    const uint32_t rva_lookup_pg    = (SYM_RVA_LookupProvGroup < sym_rvas.size()) ? sym_rvas[SYM_RVA_LookupProvGroup] : 0u;
    const uint32_t rva_trig_src_ctry = (SYM_RVA_TrigGetSrcCountry < sym_rvas.size()) ? sym_rvas[SYM_RVA_TrigGetSrcCountry] : 0u;
    const uint32_t rva_rk_entry     = (SYM_kHookRefreshKnowledge < sym_rvas.size()) ? sym_rvas[SYM_kHookRefreshKnowledge] : 0u;
    const uint32_t rva_ctry_cmods   = (SYM_kHookCtryGetCachedMods < sym_rvas.size()) ? sym_rvas[SYM_kHookCtryGetCachedMods] : 0u;
    const uint32_t rva_ets_lookup   = (SYM_kHookEtsTableLookup < sym_rvas.size()) ? sym_rvas[SYM_kHookEtsTableLookup] : 0u;

    uint32_t rva_calc_total_unrest = 0u;
    {
        const uint32_t rva_outl = (SYM_kProbeOutlinerUpdate < sym_rvas.size()) ? sym_rvas[SYM_kProbeOutlinerUpdate] : 0u;
        uint32_t ob = 0, oe = 0;
        if (rva_outl != 0u && pe.LookupFunction(rva_outl, ob, oe) && oe > ob + 0x100u) {
            const uint8_t* of = pe.RvaToPtr(ob, oe - ob);
            const size_t osz = static_cast<size_t>(oe - ob);
            static constexpr uint8_t kPatOutlPost[] = { 0x83, 0x38, 0x00, 0x7F, 0x09, 0x83, 0xBF, 0x48 };
            if (of) {
                for (size_t k = 5u; k + sizeof(kPatOutlPost) <= osz; ++k) {
                    if (of[k - 5u] == 0xE8u && of[k] == 0x83u &&
                        std::memcmp(of + k, kPatOutlPost, sizeof(kPatOutlPost)) == 0) {
                        int32_t rel = 0;
                        std::memcpy(&rel, of + k - 4u, 4);
                        const uint32_t cand = static_cast<uint32_t>(static_cast<int64_t>(ob + k) + static_cast<int64_t>(rel));
                        if (pe.IsTextRva(cand, 32u)) {
                            rva_calc_total_unrest = cand;
                            out_wn.fn_calc_total_unrest = cand;
                            break;
                        }
                    }
                }
            }
        }
    }

    static constexpr uint8_t kPatEvOptCheck[]  = { 0xB8, 0xAC, 0x00, 0x00, 0x00, 0xBA, 0x94, 0x00, 0x00, 0x00, 0x80, 0xBE, 0xB3, 0x00, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kPatRebel100k[]   = { 0x81, 0xBF, 0x48, 0x01, 0x00, 0x00, 0xA0, 0x86, 0x01, 0x00 };
    static constexpr uint8_t kPatUnitTypeStr[] = { 0x8B, 0x47, 0x20, 0x03, 0x47, 0x1C, 0x0F, 0xAF, 0x05 };
    static constexpr uint8_t kPatAeActor[]     = { 0x41, 0x0F, 0xB7, 0x46, 0x24, 0x66, 0x89, 0x45, 0xB8 };
    static constexpr uint8_t kPatAeMurmur[]    = { 0x69, 0x02, 0x51, 0x2D, 0x9E, 0xCC, 0xC1, 0xC0, 0x0F };
    static constexpr uint8_t kPatGovLoad[]     = { 0x48, 0x8B, 0x99, 0x20, 0x14, 0x00, 0x00, 0x48, 0x85, 0xDB };
    static constexpr uint8_t kPatLdSubjFlag[]  = { 0x80, 0xBE, 0x1D, 0x01, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kPatLdMagicDiv[]  = { 0x09, 0xE1, 0xD1, 0xC6, 0x11, 0x6B, 0xF1, 0x29 };
    static constexpr uint8_t kPatWsGameOff[]   = { 0xB0, 0x23, 0x00, 0x00 };
    static constexpr uint8_t kPatCrMaxDist[]   = { 0x18, 0xDD, 0xF5, 0x05 };
    static constexpr uint8_t kPatCrSubjExt[]   = { 0x80, 0xB8, 0x45, 0x01, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kPatCrContOff[]   = { 0x38, 0x03, 0x00, 0x00 };
    static constexpr uint8_t kPatLightShip[]   = { 0x48, 0x81, 0xC1, 0x18, 0x0D, 0x00, 0x00, 0x41, 0xB8, 0x04, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kPatHeavyShip[]   = { 0x48, 0x81, 0xC1, 0x18, 0x0D, 0x00, 0x00, 0x41, 0xB8, 0x03, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kPatMul1000[]     = { 0xE8, 0x03, 0x00, 0x00 };
    static constexpr uint8_t kPatSetCtryFlag[] = { 0x48, 0x81, 0xC1, 0x70, 0x02, 0x00, 0x00, 0x41, 0xB8, 0xF8, 0x77, 0x9C, 0x02, 0x41, 0x0F, 0xB7, 0xD6, 0xE8 };
    static constexpr uint8_t kPatClrCtryFlag[] = { 0x48, 0x81, 0xC1, 0x70, 0x02, 0x00, 0x00, 0x0F, 0xB7, 0xD0, 0xE8 };
    static constexpr uint8_t kPatFormerCol[]   = { 0x48, 0x8B, 0x91, 0xC0, 0x0B, 0x00, 0x00, 0x48, 0x8B, 0xC2, 0x48, 0xC1, 0xE8, 0x38, 0x84, 0xC0 };
    static constexpr uint8_t kPatReligEn1[]    = { 0x48, 0x8D, 0x88, 0x08, 0x01, 0x00, 0x00 };
    static constexpr uint8_t kPatReligEn2[]    = { 0x49, 0x8D, 0x8A, 0x0C, 0x01, 0x00, 0x00 };
    static constexpr uint8_t kPatCtryMtthImul365[] = { 0x69, 0xD8, 0x6D, 0x01, 0x00, 0x00 };
    static constexpr uint8_t kPatCtryMtthDead[]    = { 0x83, 0xB9, 0x44, 0x13, 0x00, 0x00, 0x00 };
    static constexpr uint8_t kPatOpinVec[]         = { 0x48, 0x8B, 0xB8, 0x80, 0x23, 0x00, 0x00, 0x48, 0x8B, 0x88, 0x88, 0x23, 0x00, 0x00 };

    uint32_t we_cands[8] = {};
    uint32_t we_cand_cnt = 0;
    uint32_t ls_fn = 0, hs_fn = 0, sf_fn = 0, cf_fn = 0;
    uint32_t wi_fc_fn = 0, wi_relen_fn = 0, wj_pg_fn = 0;
    uint32_t wl_cm_fn = 0, wl_doy_fn = 0, wl_opin_fn = 0;
    uint32_t wn_evopt_fn = 0, wn_evopt_str = 0, wn_rebel_fn = 0, wn_rebel_add = 0;
    uint32_t wn_unit_str_fn = 0, wn_calc_ae_fn = 0, wn_ae_ets_g = 0;
    uint32_t ld_hit = 0, ws_hit = 0, cr_hit = 0;
    bool ld_ambig = false, ws_ambig = false, cr_ambig = false;
    bool ls_amb = false, hs_amb = false, sf_amb = false, cf_amb = false;
    bool wi_fc_amb = false, wi_relen_amb = false, wj_pg_amb = false;
    bool wl_cm_amb = false, wl_opin_amb = false;
    bool wn_evopt_amb = false, wn_rebel_amb = false, wn_unit_str_amb = false, wn_calc_ae_amb = false;

    uint64_t e8_tgt_bloom[4]{};
    auto add_e8_tgt = [&](uint32_t rva) noexcept {
        if (rva != 0u) e8_tgt_bloom[(rva >> 10) & 3u] |= (1ULL << ((rva >> 4) & 63u));
    };
    add_e8_tgt(leaf_fn);
    add_e8_tgt(rva_d18);
    add_e8_tgt(rva_flags_set);
    add_e8_tgt(rva_flags_clr);
    add_e8_tgt(rva_date_year);
    add_e8_tgt(rva_trig_src_ctry);
    add_e8_tgt(rva_lookup_pg);
    add_e8_tgt(rva_rk_entry);
    add_e8_tgt(rva_calc_total_unrest);
    add_e8_tgt(rva_ctry_cmods);
    add_e8_tgt(rva_ets_lookup);
    add_e8_tgt(rva_get_overlord);
    add_e8_tgt(rva_base_ws);
    add_e8_tgt(rva_prov_dist);

    struct E8SliceCtx {
        size_t beg = 0;
        size_t end = 0;
        uint32_t we_cands[8] = {};
        uint32_t we_cand_cnt = 0;
        uint32_t ls_fn = 0, hs_fn = 0, sf_fn = 0, cf_fn = 0;
        uint32_t wi_fc_fn = 0, wi_relen_fn = 0, wj_pg_fn = 0;
        uint32_t wl_cm_fn = 0, wl_doy_fn = 0, wl_opin_fn = 0;
        uint32_t wn_evopt_fn = 0, wn_evopt_str = 0, wn_rebel_fn = 0, wn_rebel_add = 0;
        uint32_t wn_unit_str_fn = 0, wn_calc_ae_fn = 0, wn_ae_ets_g = 0;
        uint32_t ld_hit = 0, ws_hit = 0, cr_hit = 0;
        bool ld_ambig = false, ws_ambig = false, cr_ambig = false;
        bool ls_amb = false, hs_amb = false, sf_amb = false, cf_amb = false;
        bool wi_fc_amb = false, wi_relen_amb = false, wj_pg_amb = false;
        bool wl_cm_amb = false, wl_opin_amb = false;
        bool wn_evopt_amb = false, wn_rebel_amb = false, wn_unit_str_amb = false, wn_calc_ae_amb = false;
    };

    auto run_e8_slice = [&](E8SliceCtx& s) {
        const uint8_t* p = pe.text.ptr + s.beg;
        const uint8_t* const pend = pe.text.ptr + s.end;
        while (p < pend) {
            const void* hit = std::memchr(p, 0xE8, static_cast<size_t>(pend - p));
            if (!hit) break;
            const size_t off = static_cast<size_t>(static_cast<const uint8_t*>(hit) - pe.text.ptr);
            p = static_cast<const uint8_t*>(hit) + 1;

            int32_t rel = 0;
            std::memcpy(&rel, pe.text.ptr + off + 1, 4);
            const uint32_t tgt = static_cast<uint32_t>(
                static_cast<int64_t>(pe.text.va + off + 5u) + static_cast<int64_t>(rel));

            if (((e8_tgt_bloom[(tgt >> 10) & 3u] >> ((tgt >> 4) & 63u)) & 1ULL) == 0ULL) continue;

            if (tgt == leaf_fn && leaf_fn != 0u && off >= 0x60u) {
                bool has_gov_load = false;
                const size_t win_lo = (off > 0x50u) ? (off - 0x50u) : 0u;
                for (size_t j = win_lo; j + sizeof(kPatGovLoad) <= off; ++j) {
                    if (pe.text.ptr[j] == 0x48u &&
                        std::memcmp(pe.text.ptr + j, kPatGovLoad, sizeof(kPatGovLoad)) == 0) {
                        has_gov_load = true;
                        break;
                    }
                }
                if (has_gov_load) {
                    const uint32_t cand_fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (cand_fn) {
                        bool dup = false;
                        for (uint32_t k = 0; k < s.we_cand_cnt; ++k) {
                            if (s.we_cands[k] == cand_fn) { dup = true; break; }
                        }
                        if (!dup && s.we_cand_cnt < 8u) s.we_cands[s.we_cand_cnt++] = cand_fn;
                    }
                }
                continue;
            }

            if (tgt == rva_d18 || tgt == rva_flags_set || tgt == rva_flags_clr) {
                if (off >= 32u) {
                    const uint8_t* wp = pe.text.ptr + (off - 32u);
                    const size_t wsz = 33u;
                    if (tgt == rva_d18 && rva_d18 != 0u) {
                        if (ContainsBytes(wp, wsz, kPatLightShip, sizeof(kPatLightShip))) {
                            const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                            if (fn) {
                                if (!s.ls_fn) s.ls_fn = fn;
                                else if (s.ls_fn != fn) s.ls_amb = true;
                            }
                        } else if (ContainsBytes(wp, wsz, kPatHeavyShip, sizeof(kPatHeavyShip)) &&
                                   off + 16u <= tsz &&
                                   ContainsBytes(pe.text.ptr + off + 5u, 11u, kPatMul1000, sizeof(kPatMul1000))) {
                            const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                            if (fn) {
                                if (!s.hs_fn) s.hs_fn = fn;
                                else if (s.hs_fn != fn) s.hs_amb = true;
                            }
                        }
                    } else if (tgt == rva_flags_set && rva_flags_set != 0u) {
                        if (ContainsBytes(wp, wsz, kPatSetCtryFlag, sizeof(kPatSetCtryFlag))) {
                            const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                            if (fn) {
                                if (!s.sf_fn) s.sf_fn = fn;
                                else if (s.sf_fn != fn) s.sf_amb = true;
                            }
                        }
                    } else if (tgt == rva_flags_clr && rva_flags_clr != 0u) {
                        if (ContainsBytes(wp, wsz, kPatClrCtryFlag, sizeof(kPatClrCtryFlag))) {
                            const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                            if (fn) {
                                if (!s.cf_fn) s.cf_fn = fn;
                                else if (s.cf_fn != fn) s.cf_amb = true;
                            }
                        }
                    }
                }
                continue;
            }

            if (tgt == rva_date_year && rva_date_year != 0u) {
                if (off >= sizeof(kPatReligEn1) &&
                    std::memcmp(pe.text.ptr + off - sizeof(kPatReligEn1), kPatReligEn1, sizeof(kPatReligEn1)) == 0 &&
                    off + 24u <= tsz &&
                    ContainsBytes(pe.text.ptr + off + 5u, 19u, kPatReligEn2, sizeof(kPatReligEn2))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (fn) {
                        if (!s.wi_relen_fn) s.wi_relen_fn = fn;
                        else if (s.wi_relen_fn != fn) s.wi_relen_amb = true;
                    }
                } else if (off >= 0x48u && off + 24u <= tsz &&
                           std::memcmp(pe.text.ptr + off + 5u, kPatCtryMtthImul365, sizeof(kPatCtryMtthImul365)) == 0 &&
                           pe.text.ptr[off + 18u] == 0xE8u &&
                           ContainsBytes(pe.text.ptr + off - 0x48u, 0x48u, kPatCtryMtthDead, sizeof(kPatCtryMtthDead))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    int32_t rel_doy = 0;
                    std::memcpy(&rel_doy, pe.text.ptr + off + 19u, 4);
                    const uint32_t doy_tgt = static_cast<uint32_t>(
                        static_cast<int64_t>(pe.text.va + off + 23u) + static_cast<int64_t>(rel_doy));
                    if (fn && pe.IsTextRva(doy_tgt, 8u)) {
                        if (!s.wl_cm_fn) { s.wl_cm_fn = fn; s.wl_doy_fn = doy_tgt; }
                        else if (s.wl_cm_fn != fn) s.wl_cm_amb = true;
                    }
                }
                continue;
            }

            if (tgt == rva_trig_src_ctry && rva_trig_src_ctry != 0u) {
                if (off + 0x70u <= tsz &&
                    ContainsBytes(pe.text.ptr + off + 5u, 0x6Bu, kPatOpinVec, sizeof(kPatOpinVec))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (fn) {
                        if (!s.wl_opin_fn) s.wl_opin_fn = fn;
                        else if (s.wl_opin_fn != fn) s.wl_opin_amb = true;
                    }
                }
                continue;
            }

            if (tgt == rva_lookup_pg && rva_lookup_pg != 0u) {
                uint32_t fb_beg = 0, fb_end = 0;
                const uint32_t root = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                if (root && pe.LookupFunction(root, fb_beg, fb_end) && fb_end > fb_beg) {
                    const uint8_t* fb = pe.RvaToPtr(fb_beg, fb_end - fb_beg);
                    if (fb && ContainsBytes(fb, static_cast<size_t>(fb_end - fb_beg), kPatProvGroupVec, sizeof(kPatProvGroupVec))) {
                        if (!s.wj_pg_fn) s.wj_pg_fn = fb_beg;
                        else if (s.wj_pg_fn != fb_beg) s.wj_pg_amb = true;
                    }
                }
                continue;
            }

            if (tgt == rva_rk_entry && rva_rk_entry != 0u && off >= 0x120u) {
                if (pe.text.ptr[off - 11u] == 0x48u && pe.text.ptr[off - 10u] == 0x8Du && pe.text.ptr[off - 9u] == 0x15u &&
                    ContainsBytes(pe.text.ptr + off - 0x120u, 0x120u, kPatEvOptCheck, sizeof(kPatEvOptCheck))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (fn) {
                        int32_t sdisp = 0;
                        std::memcpy(&sdisp, pe.text.ptr + off - 8u, 4);
                        const uint32_t srva = static_cast<uint32_t>(
                            static_cast<int64_t>(pe.text.va + off - 4u) + static_cast<int64_t>(sdisp));
                        if (!s.wn_evopt_fn) { s.wn_evopt_fn = fn; s.wn_evopt_str = pe.IsRdataRva(srva, 8u) ? srva : 0u; }
                        else if (s.wn_evopt_fn != fn) s.wn_evopt_amb = true;
                    }
                }
                continue;
            }

            if (tgt == rva_calc_total_unrest && rva_calc_total_unrest != 0u && off + 0x30u <= tsz) {
                if (ContainsBytes(pe.text.ptr + off + 5u, 0x20u, kPatRebel100k, sizeof(kPatRebel100k))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (fn) {
                        uint32_t add_fn = 0u;
                        for (size_t j = off + 0x1Au; j + 5u <= off + 0x30u; ++j) {
                            if (pe.text.ptr[j] == 0xE8u) {
                                int32_t arel = 0;
                                std::memcpy(&arel, pe.text.ptr + j + 1u, 4);
                                const uint32_t atgt = static_cast<uint32_t>(
                                    static_cast<int64_t>(pe.text.va + j + 5u) + static_cast<int64_t>(arel));
                                if (pe.IsTextRva(atgt, 16u)) { add_fn = atgt; break; }
                            }
                        }
                        if (!s.wn_rebel_fn) { s.wn_rebel_fn = fn; s.wn_rebel_add = add_fn; }
                        else if (s.wn_rebel_fn != fn) s.wn_rebel_amb = true;
                    }
                }
                continue;
            }

            if (tgt == rva_ctry_cmods && rva_ctry_cmods != 0u && off + 0x28u <= tsz) {
                if (ContainsBytes(pe.text.ptr + off + 5u, 0x20u, kPatUnitTypeStr, sizeof(kPatUnitTypeStr))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (fn) {
                        if (!s.wn_unit_str_fn) s.wn_unit_str_fn = fn;
                        else if (s.wn_unit_str_fn != fn) s.wn_unit_str_amb = true;
                    }
                }
                continue;
            }

            if (tgt == rva_ets_lookup && rva_ets_lookup != 0u && off >= 7u && off + 0x70u <= tsz) {
                if (pe.text.ptr[off - 7u] == 0x48u && pe.text.ptr[off - 6u] == 0x8Du && pe.text.ptr[off - 5u] == 0x0Du &&
                    ContainsBytes(pe.text.ptr + off + 5u, 0x30u, kPatAeActor, sizeof(kPatAeActor)) &&
                    ContainsBytes(pe.text.ptr + off + 0x40u, 0x30u, kPatAeMurmur, sizeof(kPatAeMurmur))) {
                    const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
                    if (fn) {
                        int32_t edisp = 0;
                        std::memcpy(&edisp, pe.text.ptr + off - 4u, 4);
                        const uint32_t erva = static_cast<uint32_t>(
                            static_cast<int64_t>(pe.text.va + off) + static_cast<int64_t>(edisp));
                        if (!s.wn_calc_ae_fn) { s.wn_calc_ae_fn = fn; s.wn_ae_ets_g = pe.IsDataRva(erva, 8u) ? erva : 0u; }
                        else if (s.wn_calc_ae_fn != fn) s.wn_calc_ae_amb = true;
                    }
                }
                continue;
            }

            if (tgt != rva_get_overlord && tgt != rva_base_ws && tgt != rva_prov_dist) continue;

            uint32_t fn_beg = 0, fn_end = 0;
            const uint32_t root = sig_engine::ResolveRootFunctionRva(pe, pe.text.va + static_cast<uint32_t>(off));
            if (!root || !pe.LookupFunction(root, fn_beg, fn_end) || fn_end <= fn_beg) continue;
            const uint8_t* fb = pe.RvaToPtr(fn_beg, fn_end - fn_beg);
            if (!fb) continue;
            const size_t fsz = static_cast<size_t>(fn_end - fn_beg);

            if (tgt == rva_get_overlord && rva_get_overlord != 0u) {
                if (ContainsBytes(fb, fsz, kPatLdSubjFlag, sizeof(kPatLdSubjFlag)) &&
                    ContainsBytes(fb, fsz, kPatLdMagicDiv, sizeof(kPatLdMagicDiv))) {
                    if (!s.ld_hit) s.ld_hit = fn_beg;
                    else if (s.ld_hit != fn_beg) s.ld_ambig = true;
                } else if (ContainsBytes(fb, fsz, kPatFormerCol, sizeof(kPatFormerCol))) {
                    if (!s.wi_fc_fn) s.wi_fc_fn = fn_beg;
                    else if (s.wi_fc_fn != fn_beg) s.wi_fc_amb = true;
                }
            } else if (tgt == rva_base_ws && rva_base_ws != 0u && rva_date_year != 0u) {
                if (ContainsBytes(fb, fsz, kPatWsGameOff, sizeof(kPatWsGameOff)) &&
                    FnContainsCallTo(pe, fn_beg, fn_end, rva_date_year)) {
                    if (!s.ws_hit) s.ws_hit = fn_beg;
                    else if (s.ws_hit != fn_beg) s.ws_ambig = true;
                }
            } else if (tgt == rva_prov_dist && rva_prov_dist != 0u && fn_beg != rva_in_range) {
                if (ContainsBytes(fb, fsz, kPatCrMaxDist, sizeof(kPatCrMaxDist)) &&
                    ContainsBytes(fb, fsz, kPatCrSubjExt, sizeof(kPatCrSubjExt)) &&
                    ContainsBytes(fb, fsz, kPatCrContOff, sizeof(kPatCrContOff))) {
                    if (!s.cr_hit) s.cr_hit = fn_beg;
                    else if (s.cr_hit != fn_beg) s.cr_ambig = true;
                }
            }
        }
    };

    const size_t e8_total = tsz - 5u;
    E8SliceCtx e8_slices[4]{};
    if (!is_live_relocated && e8_total >= 0x40000u) {
        const size_t chunk = e8_total / 4u;
        struct E8Thunk {
            decltype(run_e8_slice)* fn;
            E8SliceCtx* ctx;
            static DWORD WINAPI Entry(LPVOID p) {
                auto* t = static_cast<E8Thunk*>(p);
                (*t->fn)(*t->ctx);
                return 0;
            }
        };
        E8Thunk thunks[3]{};
        HANDLE hs[3] = { nullptr, nullptr, nullptr };
        for (size_t i = 0; i < 4u; ++i) {
            e8_slices[i].beg = i * chunk;
            e8_slices[i].end = (i == 3u) ? e8_total : (i + 1u) * chunk;
        }
        for (size_t i = 1u; i < 4u; ++i) {
            thunks[i - 1u] = { &run_e8_slice, &e8_slices[i] };
            hs[i - 1u] = CreateThread(nullptr, 0, &E8Thunk::Entry, &thunks[i - 1u], 0, nullptr);
            if (!hs[i - 1u]) run_e8_slice(e8_slices[i]);
        }
        run_e8_slice(e8_slices[0]);
        for (size_t i = 0; i < 3u; ++i) {
            if (hs[i]) { WaitForSingleObject(hs[i], INFINITE); CloseHandle(hs[i]); }
        }
    } else {
        e8_slices[0].beg = 0u;
        e8_slices[0].end = e8_total;
        run_e8_slice(e8_slices[0]);
    }

    auto merge_one = [](uint32_t& dst, bool& damb, uint32_t src, bool samb) noexcept {
        if (samb) damb = true;
        if (src) {
            if (!dst) dst = src;
            else if (dst != src) damb = true;
        }
    };
    auto merge_pair = [](uint32_t& d1, uint32_t& d2, bool& damb, uint32_t s1, uint32_t s2, bool samb) noexcept {
        if (samb) damb = true;
        if (s1) {
            if (!d1) { d1 = s1; d2 = s2; }
            else if (d1 != s1) damb = true;
        }
    };
    for (const auto& s : e8_slices) {
        for (uint32_t k = 0; k < s.we_cand_cnt; ++k) {
            bool dup = false;
            for (uint32_t j = 0; j < we_cand_cnt; ++j) {
                if (we_cands[j] == s.we_cands[k]) { dup = true; break; }
            }
            if (!dup && we_cand_cnt < 8u) we_cands[we_cand_cnt++] = s.we_cands[k];
        }
        merge_one(ls_fn, ls_amb, s.ls_fn, s.ls_amb);
        merge_one(hs_fn, hs_amb, s.hs_fn, s.hs_amb);
        merge_one(sf_fn, sf_amb, s.sf_fn, s.sf_amb);
        merge_one(cf_fn, cf_amb, s.cf_fn, s.cf_amb);
        merge_one(wi_fc_fn, wi_fc_amb, s.wi_fc_fn, s.wi_fc_amb);
        merge_one(wi_relen_fn, wi_relen_amb, s.wi_relen_fn, s.wi_relen_amb);
        merge_one(wj_pg_fn, wj_pg_amb, s.wj_pg_fn, s.wj_pg_amb);
        merge_pair(wl_cm_fn, wl_doy_fn, wl_cm_amb, s.wl_cm_fn, s.wl_doy_fn, s.wl_cm_amb);
        merge_one(wl_opin_fn, wl_opin_amb, s.wl_opin_fn, s.wl_opin_amb);
        merge_pair(wn_evopt_fn, wn_evopt_str, wn_evopt_amb, s.wn_evopt_fn, s.wn_evopt_str, s.wn_evopt_amb);
        merge_pair(wn_rebel_fn, wn_rebel_add, wn_rebel_amb, s.wn_rebel_fn, s.wn_rebel_add, s.wn_rebel_amb);
        merge_one(wn_unit_str_fn, wn_unit_str_amb, s.wn_unit_str_fn, s.wn_unit_str_amb);
        merge_pair(wn_calc_ae_fn, wn_ae_ets_g, wn_calc_ae_amb, s.wn_calc_ae_fn, s.wn_ae_ets_g, s.wn_calc_ae_amb);
        merge_one(ld_hit, ld_ambig, s.ld_hit, s.ld_ambig);
        merge_one(ws_hit, ws_ambig, s.ws_hit, s.ws_ambig);
        merge_one(cr_hit, cr_ambig, s.cr_hit, s.cr_ambig);
    }

    if (ls_amb) ls_fn = 0u;
    if (hs_amb) hs_fn = 0u;
    if (sf_amb) sf_fn = 0u;
    if (cf_amb) cf_fn = 0u;
    if (wi_fc_amb)    wi_fc_fn    = 0u;
    if (wi_relen_amb) wi_relen_fn = 0u;
    if (wj_pg_amb)    wj_pg_fn    = 0u;
    if (!wl_cm_amb && wl_cm_fn != 0u) {
        out_wl.ctry_check_rand_ev_fn = wl_cm_fn;
        out_wl.date_get_doy_fn       = wl_doy_fn;
    }
    if (wl_opin_amb) wl_opin_fn = 0u;
    if (!wn_evopt_amb && wn_evopt_fn != 0u) {
        out_wn.fn_sel_ev_opt       = wn_evopt_fn;
        out_wn.str_evopt_rk_reason = wn_evopt_str;
        const uint8_t* ep = pe.RvaToPtr(wn_evopt_fn, 0x30u);
        if (ep) {
            for (size_t k = 0; k + 9u <= 0x30u; ++k) {
                if (ep[k] == 0x48u && ep[k + 1u] == 0x83u && ep[k + 2u] == 0xC1u &&
                    ep[k + 3u] == 0x58u && ep[k + 4u] == 0xE8u) {
                    int32_t hrel = 0;
                    std::memcpy(&hrel, ep + k + 5u, 4);
                    const uint32_t htgt = static_cast<uint32_t>(
                        static_cast<int64_t>(wn_evopt_fn + k + 9u) + static_cast<int64_t>(hrel));
                    if (pe.IsTextRva(htgt, 16u)) out_wn.fn_resolve_ev_handle = htgt;
                    break;
                }
            }
        }
    }
    if (!wn_rebel_amb && wn_rebel_fn != 0u) {
        out_wn.fn_rebel_short_circuit = wn_rebel_fn;
        out_wn.fn_rebel_add_a85650    = wn_rebel_add;
    }
    if (!wn_unit_str_amb && wn_unit_str_fn != 0u) {
        static constexpr uint8_t kPatProv594[8] = { 0x94, 0x05, 0x00, 0x00, 0xE8, 0x03, 0x00, 0x00 };
        const uint8_t* ufp = pe.RvaToPtr(wn_unit_str_fn, 0xD20u);
        if (ufp && ContainsBytes(ufp, 0xD20u, kPatProv594, sizeof(kPatProv594))) {
            out_wn.fn_calc_unit_type_str = wn_unit_str_fn;
        }
    }
    if (!wn_calc_ae_amb && wn_calc_ae_fn != 0u) {
        out_wn.fn_calc_ae     = wn_calc_ae_fn;
        out_wn.g_ae_cache_ets = wn_ae_ets_g;
    }

    {
        const uint64_t pb       = pe.ptr_base;
        const uint64_t ls_va    = ls_fn  ? (pb + ls_fn)  : 0ULL;
        const uint64_t hs_va    = hs_fn  ? (pb + hs_fn)  : 0ULL;
        const uint64_t sf_va    = sf_fn  ? (pb + sf_fn)  : 0ULL;
        const uint64_t cf_va    = cf_fn  ? (pb + cf_fn)  : 0ULL;
        const uint64_t wi_fc_va = wi_fc_fn    ? (pb + wi_fc_fn)    : 0ULL;
        const uint64_t wi_re_va = wi_relen_fn ? (pb + wi_relen_fn) : 0ULL;
        const uint64_t wj_pg_va = wj_pg_fn    ? (pb + wj_pg_fn)    : 0ULL;
        const uint64_t wl_op_va = wl_opin_fn  ? (pb + wl_opin_fn)  : 0ULL;
        const uint64_t wn_ev_va = out_wn.fn_sel_ev_opt ? (pb + out_wn.fn_sel_ev_opt) : 0ULL;
        uint64_t we_vas[8] = {};
        for (uint32_t k = 0; k < we_cand_cnt; ++k) we_vas[k] = pb + we_cands[k];

        uint32_t hit_fn = 0, hit_vtbl = 0;
        bool we_ambig = false, ls_v_amb = false, hs_v_amb = false, sf_v_amb = false, cf_v_amb = false;
        bool wfc_amb = false, wre_amb = false, wj_pg_v_amb = false, wl_op_amb = false, wn_ev_slot_amb = false;

        const size_t qcnt = rsz / 8u;
        const auto* qp = reinterpret_cast<const uint64_t*>(pe.rdata.ptr);
        const uint32_t t_va_lo = pe.text.va;
        const uint32_t t_va_hi = pe.text.va + static_cast<uint32_t>(tsz);
        auto is_text_va = [&](uint64_t va) noexcept -> bool {
            if (va < pb) return false;
            const uint64_t r = va - pb;
            return r >= t_va_lo && r < t_va_hi;
        };
        auto check_s13_eq_s14 = [&](size_t base_idx) noexcept -> bool {
            if (base_idx + 14u >= qcnt) return false;
            const uint64_t s13 = qp[base_idx + 13u];
            const uint64_t s14 = qp[base_idx + 14u];
            return s13 != 0ULL && s13 == s14 && is_text_va(s13);
        };
        auto record_trig_v = [&](size_t qi_cur, uint32_t& dst, bool& amb) noexcept {
            const size_t bi = qi_cur - 6u;
            if (check_s13_eq_s14(bi)) {
                const uint32_t br = pe.rdata.va + static_cast<uint32_t>(bi * 8u);
                if (!dst) dst = br;
                else if (dst != br) amb = true;
            }
        };

        for (size_t qi = 6u; qi < qcnt; ++qi) {
            const uint64_t v = qp[qi];
            if (v < pb || (v - pb) >= pe.size_of_image) continue;

            if (v == ls_va && ls_va != 0ULL) {
                record_trig_v(qi, out_wh.lship_vtbl, ls_v_amb);
            } else if (v == hs_va && hs_va != 0ULL) {
                record_trig_v(qi, out_wh.hship_vtbl, hs_v_amb);
            } else if (v == wi_fc_va && wi_fc_va != 0ULL) {
                record_trig_v(qi, out_wi.former_col_vtbl, wfc_amb);
            } else if (v == wi_re_va && wi_re_va != 0ULL) {
                record_trig_v(qi, out_wi.relig_en_vtbl, wre_amb);
            } else if (v == wj_pg_va && wj_pg_va != 0ULL) {
                const size_t bi_pg = qi - 6u;
                if (is_text_va(qp[bi_pg])) {
                    const uint32_t br = pe.rdata.va + static_cast<uint32_t>(bi_pg * 8u);
                    if (!out_wj.prov_group_vtbl) out_wj.prov_group_vtbl = br;
                    else if (out_wj.prov_group_vtbl != br) wj_pg_v_amb = true;
                }
            } else if (v == wl_op_va && wl_op_va != 0ULL) {
                const size_t bi_op = qi - 6u;
                if (is_text_va(qp[bi_op])) {
                    const uint32_t br = pe.rdata.va + static_cast<uint32_t>(bi_op * 8u);
                    if (!out_wl.trig_has_opinion_vtbl) out_wl.trig_has_opinion_vtbl = br;
                    else if (out_wl.trig_has_opinion_vtbl != br) wl_op_amb = true;
                }
            } else if (v == sf_va && sf_va != 0ULL && qi >= 15u) {
                const uint32_t br = pe.rdata.va + static_cast<uint32_t>((qi - 15u) * 8u);
                if (!out_wh.set_cflag_vtbl) { out_wh.set_cflag_vtbl = br; out_wh.set_cflag_fn = sf_fn; }
                else if (out_wh.set_cflag_vtbl != br) sf_v_amb = true;
            } else if (v == cf_va && cf_va != 0ULL && qi >= 15u) {
                const uint32_t br = pe.rdata.va + static_cast<uint32_t>((qi - 15u) * 8u);
                if (!out_wh.clr_cflag_vtbl) { out_wh.clr_cflag_vtbl = br; out_wh.clr_cflag_fn = cf_fn; }
                else if (out_wh.clr_cflag_vtbl != br) cf_v_amb = true;
            } else if (v == wn_ev_va && wn_ev_va != 0ULL) {
                const uint32_t sr = pe.rdata.va + static_cast<uint32_t>(qi * 8u);
                if (!out_wn.vtbl_sel_ev_opt_slot) out_wn.vtbl_sel_ev_opt_slot = sr;
                else if (out_wn.vtbl_sel_ev_opt_slot != sr) wn_ev_slot_amb = true;
            } else if (we_cand_cnt > 0u) {
                for (uint32_t k = 0; k < we_cand_cnt; ++k) {
                    if (v == we_vas[k]) {
                        const size_t bi = qi - 6u;
                        if (check_s13_eq_s14(bi)) {
                            const uint32_t br = pe.rdata.va + static_cast<uint32_t>(bi * 8u);
                            if (!hit_vtbl) { hit_fn = we_cands[k]; hit_vtbl = br; }
                            else if (hit_vtbl != br) we_ambig = true;
                        }
                        break;
                    }
                }
            }
        }

        for (int ti = 0; ti < 2; ++ti) {
            if (tv_handles[ti]) {
                WaitForSingleObject(tv_handles[ti], INFINITE);
                CloseHandle(tv_handles[ti]);
            } else {
                run_trig_vtbl_slice(tv_ctx[ti]);
            }
        }

        bool abs_v_amb = false, wis_amb = false, wnl_amb = false, wgr_amb = false, wnh_amb = false, wud_amb = false;
        bool wj_tn_amb = false, wj_ac_amb = false, wj_hre_amb = false, wj_oc_amb = false, wj_rev_amb = false;
        bool wk_nssh_amb = false, wl_hoa_amb = false, wl_core_amb = false, wl_dev_amb = false;
        bool wm_save_et_amb = false, wm_rem_bldg_amb = false, wn_nb_amb = false, wn_dyn_amb = false;
        for (const auto& c : tv_ctx) {
            merge_one(out_wh.abs_vtbl, abs_v_amb, c.abs_vtbl, c.abs_amb);
            merge_one(out_wi.is_island_vtbl, wis_amb, c.is_island_vtbl, c.wis_amb);
            merge_one(out_wi.num_loans_vtbl, wnl_amb, c.num_loans_vtbl, c.wnl_amb);
            merge_one(out_wi.gov_rank_vtbl, wgr_amb, c.gov_rank_vtbl, c.wgr_amb);
            merge_one(out_wi.norm_hist_vtbl, wnh_amb, c.norm_hist_vtbl, c.wnh_amb);
            merge_pair(out_wi.uses_doom_vtbl, out_wi.uses_doom_fn, wud_amb, c.uses_doom_vtbl, c.uses_doom_fn, c.wud_amb);
            merge_one(out_wj.same_tn_vtbl, wj_tn_amb, c.same_tn_vtbl, c.wj_tn_amb);
            merge_one(out_wj.owner_acc_cult_vtbl, wj_ac_amb, c.owner_acc_cult_vtbl, c.wj_ac_amb);
            merge_one(out_wj.is_part_hre_vtbl, wj_hre_amb, c.is_part_hre_vtbl, c.wj_hre_amb);
            merge_one(out_wj.owner_cult_vtbl, wj_oc_amb, c.owner_cult_vtbl, c.wj_oc_amb);
            merge_one(out_wj.is_rev_vtbl, wj_rev_amb, c.is_rev_vtbl, c.wj_rev_amb);
            merge_one(out_wk.non_sov_subj_holds_vtbl, wk_nssh_amb, c.non_sov_subj_holds_vtbl, c.wk_nssh_amb);
            merge_one(out_wl.trig_is_home_owner_area_vtbl, wl_hoa_amb, c.trig_is_home_owner_area_vtbl, c.wl_hoa_amb);
            merge_one(out_wl.trig_is_core_vtbl, wl_core_amb, c.trig_is_core_vtbl, c.wl_core_amb);
            merge_one(out_wl.trig_development_vtbl, wl_dev_amb, c.trig_development_vtbl, c.wl_dev_amb);
            merge_one(out_wl.trig_has_opinion_vtbl, wl_op_amb, c.trig_has_opinion_vtbl, c.wl_op_amb);
            merge_pair(out_wm.vtbl_save_et_eff, out_wm.fn_save_et_scope, wm_save_et_amb, c.vtbl_save_et_eff, c.fn_save_et_scope, c.wm_save_et_amb);
            merge_pair(out_wm.vtbl_rem_bldg_eff, out_wm.fn_rem_bldg_eff, wm_rem_bldg_amb, c.vtbl_rem_bldg_eff, c.fn_rem_bldg_eff, c.wm_rem_bldg_amb);
            merge_one(out_wn.vtbl_trig_is_neighbor, wn_nb_amb, c.vtbl_trig_is_neighbor, c.wn_nb_amb);
            if (c.wn_dyn_amb) wn_dyn_amb = true;
            if (c.vtbl_trig_dynasty) {
                if (!out_wn.vtbl_trig_dynasty) {
                    out_wn.vtbl_trig_dynasty    = c.vtbl_trig_dynasty;
                    out_wn.fn_trig_dynasty      = c.fn_trig_dynasty;
                    out_wn.fn_ruler_has_dynasty = c.fn_ruler_has_dynasty;
                } else if (out_wn.vtbl_trig_dynasty != c.vtbl_trig_dynasty) {
                    wn_dyn_amb = true;
                }
            }
        }
        if (hit_fn && hit_vtbl && !we_ambig) { out_we_fn = hit_fn; out_we_vtbl = hit_vtbl; }
        if (abs_v_amb) out_wh.abs_vtbl = 0u;
        if (ls_v_amb)  out_wh.lship_vtbl = 0u;
        if (hs_v_amb)  out_wh.hship_vtbl = 0u;
        if (sf_v_amb)  { out_wh.set_cflag_vtbl = 0u; out_wh.set_cflag_fn = 0u; }
        if (cf_v_amb)  { out_wh.clr_cflag_vtbl = 0u; out_wh.clr_cflag_fn = 0u; }
        if (wfc_amb) out_wi.former_col_vtbl = 0u;
        if (wis_amb) out_wi.is_island_vtbl  = 0u;
        if (wnl_amb) out_wi.num_loans_vtbl  = 0u;
        if (wgr_amb) out_wi.gov_rank_vtbl   = 0u;
        if (wnh_amb) out_wi.norm_hist_vtbl  = 0u;
        if (wre_amb) out_wi.relig_en_vtbl   = 0u;
        if (wud_amb) { out_wi.uses_doom_vtbl = 0u; out_wi.uses_doom_fn = 0u; }
        if (wj_tn_amb)   out_wj.same_tn_vtbl        = 0u;
        if (wj_ac_amb)   out_wj.owner_acc_cult_vtbl = 0u;
        if (wj_hre_amb)  out_wj.is_part_hre_vtbl    = 0u;
        if (wj_oc_amb)   out_wj.owner_cult_vtbl     = 0u;
        if (wj_pg_v_amb) out_wj.prov_group_vtbl     = 0u;
        if (wj_rev_amb)  out_wj.is_rev_vtbl         = 0u;
        if (wk_nssh_amb) out_wk.non_sov_subj_holds_vtbl     = 0u;
        if (wl_hoa_amb)  out_wl.trig_is_home_owner_area_vtbl = 0u;
        if (wl_core_amb) out_wl.trig_is_core_vtbl            = 0u;
        if (wl_dev_amb)  out_wl.trig_development_vtbl        = 0u;
        if (wl_op_amb)   out_wl.trig_has_opinion_vtbl        = 0u;
        if (wm_save_et_amb) { out_wm.vtbl_save_et_eff = 0u; out_wm.fn_save_et_scope = 0u; }
        if (wm_rem_bldg_amb) { out_wm.vtbl_rem_bldg_eff = 0u; out_wm.fn_rem_bldg_eff = 0u; }
        if (wn_ev_slot_amb) out_wn.vtbl_sel_ev_opt_slot = 0u;
        if (wn_nb_amb)      out_wn.vtbl_trig_is_neighbor = 0u;
        if (wn_dyn_amb)     { out_wn.vtbl_trig_dynasty = 0u; out_wn.fn_trig_dynasty = 0u; out_wn.fn_ruler_has_dynasty = 0u; }
    }

    if (ld_hit && !ld_ambig) out_wg.ld_fn        = ld_hit;
    if (ws_hit && !ws_ambig) out_wg.warscore_fn  = ws_hit;
    if (cr_hit && !cr_ambig) out_wg.corerange_fn = cr_hit;

    static constexpr uint8_t kPatAddAction[] = {
        0x80, 0x7B, 0x24, 0x00, 0x75, 0x04, 0xC6, 0x43, 0x24, 0x01,
        0x89, 0x43, 0x28, 0x8B, 0x07, 0xC1, 0xE8, 0x1F, 0x84, 0xC0
    };
    uint32_t act_hit = 0, act_site_rva = 0, act_end = 0;
    bool act_ambig = false;
    if (rva_aifm != 0u) {
        uint32_t fm_beg = 0, fm_end = 0;
        if (pe.LookupFunction(rva_aifm, fm_beg, fm_end) && fm_end > fm_beg) {
            std::vector<uint32_t> hop1;
            hop1.reserve(64);
            EnumDirectCallees(pe, fm_beg, fm_end, hop1);
            std::vector<uint32_t> hop2;
            hop2.reserve(128);
            for (uint32_t f1 : hop1) {
                uint32_t b1 = 0, e1 = 0;
                if (!pe.LookupFunction(f1, b1, e1) || e1 <= b1) continue;
                EnumDirectCallees(pe, b1, e1, hop2);
            }
            for (uint32_t f2 : hop2) {
                uint32_t b2 = 0, e2 = 0;
                if (!pe.LookupFunction(f2, b2, e2) || e2 <= b2) continue;
                const uint8_t* fb = pe.RvaToPtr(b2, e2 - b2);
                const size_t fsz = static_cast<size_t>(e2 - b2);
                if (!fb || fsz < sizeof(kPatAddAction)) continue;
                const uint8_t* q = fb;
                const uint8_t* const qend = fb + fsz - sizeof(kPatAddAction) + 1u;
                while (q < qend) {
                    const void* h = std::memchr(q, kPatAddAction[0], static_cast<size_t>(qend - q));
                    if (!h) break;
                    const auto* hp = static_cast<const uint8_t*>(h);
                    if (std::memcmp(hp, kPatAddAction, sizeof(kPatAddAction)) == 0) {
                        const uint32_t s_rva = b2 + static_cast<uint32_t>(hp - fb);
                        if (!act_hit) {
                            act_hit = b2; act_end = e2; act_site_rva = s_rva;
                        } else if (act_hit != b2) {
                            act_ambig = true;
                        }
                        break;
                    }
                    q = hp + 1;
                }
            }
        }
    }
    if (!act_hit && !act_ambig) {
        const uint8_t* q = pe.text.ptr + 6u;
        const uint8_t* const qend = pe.text.ptr + tsz - (sizeof(kPatAddAction) - 6u);
        while (q < qend) {
            const void* hit = std::memchr(q, 0xC6, static_cast<size_t>(qend - q));
            if (!hit) break;
            const size_t off = static_cast<size_t>(static_cast<const uint8_t*>(hit) - pe.text.ptr) - 6u;
            if (std::memcmp(pe.text.ptr + off, kPatAddAction, sizeof(kPatAddAction)) == 0) {
                const uint32_t s_rva = pe.text.va + static_cast<uint32_t>(off);
                const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, s_rva);
                uint32_t fb_beg = 0, fb_end = 0;
                if (fn && pe.LookupFunction(fn, fb_beg, fb_end) && fb_end > fb_beg) {
                    if (!act_hit) {
                        act_hit      = fb_beg;
                        act_end      = fb_end;
                        act_site_rva = s_rva;
                    } else if (act_hit != fb_beg) {
                        act_ambig = true;
                        break;
                    }
                }
            }
            q = static_cast<const uint8_t*>(hit) + 1;
        }
    }
    if (!act_hit && !act_ambig) {
        bool used_fb = false;
        const uint32_t site_rva = sig_engine::FindUniqueAutoWildcard(
            pe, kPatAddAction, sizeof(kPatAddAction), nullptr, &used_fb,
            sig_engine::AutoWildcardScanMode::TextExactRva);
        if (site_rva != 0u) {
            const uint32_t fn = sig_engine::ResolveRootFunctionRva(pe, site_rva);
            uint32_t fb_beg = 0, fb_end = 0;
            if (fn && pe.LookupFunction(fn, fb_beg, fb_end) && fb_end > fb_beg) {
                act_hit      = fb_beg;
                act_end      = fb_end;
                act_site_rva = site_rva;
                if (used_fb) ++out_aw_rescued;
            }
        }
    }
    if (act_hit && !act_ambig) {
        ExtractWaveG2FromAddActionFn(pe, act_hit, act_end, act_site_rva, sizeof(kPatAddAction), out_wg);
    }

    auto read_rel32_call = [&](const uint8_t* buf, uint32_t base_rva, size_t e8_off) -> uint32_t {
        if (buf[e8_off] != 0xE8u) return 0u;
        int32_t rel = 0;
        std::memcpy(&rel, buf + e8_off + 1u, 4);
        const uint32_t tgt = static_cast<uint32_t>(
            static_cast<int64_t>(base_rva + e8_off + 5u) + static_cast<int64_t>(rel));
        return pe.IsTextRva(tgt, 16u) ? tgt : 0u;
    };
    auto read_rip_data = [&](const uint8_t* buf, uint32_t base_rva, size_t disp_off) -> uint32_t {
        int32_t disp = 0;
        std::memcpy(&disp, buf + disp_off, 4);
        const uint32_t rva = static_cast<uint32_t>(
            static_cast<int64_t>(base_rva + disp_off + 4u) + static_cast<int64_t>(disp));
        return pe.IsDataRva(rva, 4u) ? rva : 0u;
    };

    const uint32_t rva_mon_ser = (SYM_kHookCtryMonthlySerial < sym_rvas.size()) ? sym_rvas[SYM_kHookCtryMonthlySerial] : 0u;
    if (rva_mon_ser != 0u) {
        uint32_t mb = 0, me = 0;
        if (pe.LookupFunction(rva_mon_ser, mb, me) && me > mb + 64u) {
            const uint8_t* fb = pe.RvaToPtr(mb, me - mb);
            const size_t fsz = static_cast<size_t>(me - mb);
            if (fb) {
                uint32_t td_hit = 0, pp_hit = 0;
                bool td_amb = false;
                for (size_t k = 0; k + 34u <= fsz; ++k) {
                    if (fb[k] == 0x33u && fb[k + 1] == 0xD2u &&
                        fb[k + 2] == 0x49u && fb[k + 3] == 0x8Bu && fb[k + 4] == 0xCCu && fb[k + 5] == 0xE8u &&
                        fb[k + 10] == 0x49u && fb[k + 11] == 0x8Bu && fb[k + 12] == 0xCCu && fb[k + 13] == 0xE8u &&
                        fb[k + 18] == 0x49u && fb[k + 19] == 0x8Bu && fb[k + 20] == 0xCCu && fb[k + 21] == 0xE8u &&
                        fb[k + 26] == 0x4Du && fb[k + 27] == 0x39u && fb[k + 28] == 0xB4u && fb[k + 29] == 0x24u &&
                        fb[k + 30] == 0x90u && fb[k + 31] == 0x0Fu && fb[k + 32] == 0x00u && fb[k + 33] == 0x00u) {
                        const uint32_t c1 = read_rel32_call(fb, mb, k + 5u);
                        const uint32_t c3 = read_rel32_call(fb, mb, k + 21u);
                        if (c1 && c3) {
                            if (!td_hit) { td_hit = c1; pp_hit = c3; }
                            else if (td_hit != c1 || pp_hit != c3) td_amb = true;
                        }
                    }
                }
                if (td_hit && pp_hit && !td_amb) {
                    out_wk.upd_tot_dev_fn = td_hit;
                    out_wk.upd_pp_fn      = pp_hit;
                }

                static constexpr uint8_t kPatUpkCall[] = { 0x45, 0x33, 0xC0, 0x33, 0xD2, 0x49, 0x8B, 0xCC, 0xE8 };
                static constexpr uint8_t kPatUpkA[]    = { 0x48, 0x81, 0xC1, 0x40, 0x01, 0x00, 0x00 };
                static constexpr uint8_t kPatUpkB[]    = { 0x45, 0x8B, 0xA7, 0xC4, 0x98, 0x00, 0x00 };
                uint32_t upk_hit = 0;
                bool upk_amb = false;
                for (size_t k = 0; k + sizeof(kPatUpkCall) + 4u <= fsz; ++k) {
                    if (fb[k] == 0x45u && std::memcmp(fb + k, kPatUpkCall, sizeof(kPatUpkCall)) == 0) {
                        const uint32_t cand = read_rel32_call(fb, mb, k + 8u);
                        uint32_t cb = 0, ce = 0;
                        if (cand && pe.LookupFunction(cand, cb, ce) && cb == cand && ce > cb + 64u) {
                            const uint8_t* cf = pe.RvaToPtr(cb, ce - cb);
                            const size_t csz = static_cast<size_t>(ce - cb);
                            if (cf && ContainsBytes(cf, csz, kPatUpkA, sizeof(kPatUpkA)) &&
                                ContainsBytes(cf, csz, kPatUpkB, sizeof(kPatUpkB))) {
                                if (!upk_hit) upk_hit = cand;
                                else if (upk_hit != cand) upk_amb = true;
                            }
                        }
                    }
                }
                if (upk_hit && !upk_amb) {
                    out_wk.power_upkeep_fn = upk_hit;
                }
            }
        }
    }

    if (out_wk.power_upkeep_fn != 0u) {
        uint32_t ub = 0, ue = 0;
        if (pe.LookupFunction(out_wk.power_upkeep_fn, ub, ue) && ue > ub + 64u) {
            const uint8_t* fb = pe.RvaToPtr(ub, ue - ub);
            const size_t fsz = static_cast<size_t>(ue - ub);
            if (fb) {
                static constexpr uint8_t kPatBase[] = { 0x48, 0x81, 0xC1, 0x40, 0x01, 0x00, 0x00, 0x4D, 0x8B, 0xC8, 0x45, 0x33, 0xC0, 0xE8 };
                static constexpr uint8_t kPatLdr[]  = { 0x44, 0x03, 0xEE, 0x33, 0xD2, 0x49, 0x8B, 0xCF, 0xE8 };
                static constexpr uint8_t kPatHas[]  = { 0xBA, 0xDD, 0x00, 0x00, 0x00, 0xE8 };
                static constexpr uint8_t kPatCost[] = { 0x0F, 0x4F, 0xD6, 0x0F, 0xAF, 0x15 };
                for (size_t k = 0; k + 18u <= fsz; ++k) {
                    if (!out_wk.power_upkeep_base_fn && fb[k] == 0x48u &&
                        std::memcmp(fb + k, kPatBase, sizeof(kPatBase)) == 0) {
                        out_wk.power_upkeep_base_fn = read_rel32_call(fb, ub, k + sizeof(kPatBase) - 1u);
                    }
                    if (!out_wk.max_free_dip_ldr_fn && fb[k] == 0x44u &&
                        std::memcmp(fb + k, kPatLdr, sizeof(kPatLdr)) == 0) {
                        out_wk.max_free_dip_ldr_fn = read_rel32_call(fb, ub, k + sizeof(kPatLdr) - 1u);
                    }
                    if (!out_wk.cmod_has_mod_fn && fb[k] == 0xBAu &&
                        std::memcmp(fb + k, kPatHas, sizeof(kPatHas)) == 0) {
                        out_wk.cmod_has_mod_fn = read_rel32_call(fb, ub, k + sizeof(kPatHas) - 1u);
                    }
                    if (!out_wk.leader_upkeep_cost_g && fb[k] == 0x0Fu &&
                        std::memcmp(fb + k, kPatCost, sizeof(kPatCost)) == 0) {
                        out_wk.leader_upkeep_cost_g = read_rip_data(fb, ub, k + sizeof(kPatCost));
                    }
                }
            }
        }
    }

    if (out_wk.upd_tot_dev_fn != 0u) {
        uint32_t db = 0, de = 0;
        if (pe.LookupFunction(out_wk.upd_tot_dev_fn, db, de) && de > db + 64u) {
            const uint8_t* fb = pe.RvaToPtr(db, de - db);
            const size_t fsz = static_cast<size_t>(de - db);
            if (fb) {
                static constexpr uint8_t kPatDevCap[] = { 0x89, 0x45, 0x50, 0x48, 0xC7, 0x44, 0x24, 0x28, 0x2D, 0x2D, 0x2D, 0x00 };
                static constexpr uint8_t kPatE2C[]    = { 0x41, 0x89, 0xBD, 0x30, 0x0E, 0x00, 0x00, 0x48, 0x8D, 0x55, 0x50, 0x49, 0x8B, 0xCD, 0xE8 };
                static constexpr uint8_t kPatE34Cmp[] = { 0x48, 0x8B, 0xC8, 0x8B, 0x10, 0x3B, 0xD7 };
                for (size_t k = 0; k + 20u <= fsz; ++k) {
                    if (!out_wk.upd_tot_dev_chk_fn && fb[k] == 0xB2u && fb[k + 1] == 0x01u &&
                        fb[k + 2] == 0x48u && fb[k + 3] == 0x8Bu && fb[k + 4] == 0x0Du && fb[k + 9] == 0xE8u) {
                        out_wk.upd_tot_dev_chk_fn = read_rel32_call(fb, db, k + 9u);
                    }
                    if (!out_wk.calc_tot_dev_fn && fb[k] == 0x49u && fb[k + 1] == 0x8Bu && fb[k + 2] == 0xCDu &&
                        fb[k + 3] == 0xE8u && fb[k + 8] == 0x8Bu && fb[k + 9] == 0x00u &&
                        fb[k + 10] == 0x41u && fb[k + 11] == 0x89u && fb[k + 12] == 0x85u &&
                        fb[k + 13] == 0x20u && fb[k + 14] == 0x0Eu) {
                        out_wk.calc_tot_dev_fn = read_rel32_call(fb, db, k + 3u);
                    }
                    if (!out_wk.dev_cap_g && k >= 6u && fb[k - 6u] == 0x8Bu && fb[k - 5u] == 0x05u &&
                        std::memcmp(fb + k, kPatDevCap, sizeof(kPatDevCap)) == 0) {
                        out_wk.dev_cap_g = read_rip_data(fb, db, k - 4u);
                    }
                    if (!out_wk.upd_tot_dev_e2c_fn && fb[k] == 0x41u &&
                        std::memcmp(fb + k, kPatE2C, sizeof(kPatE2C)) == 0) {
                        out_wk.upd_tot_dev_e2c_fn = read_rel32_call(fb, db, k + sizeof(kPatE2C) - 1u);
                    }
                    if (!out_wk.e34_max_g && fb[k] == 0x4Cu && fb[k + 1] == 0x8Du && fb[k + 2] == 0x40u && fb[k + 3] == 0x08u &&
                        fb[k + 4] == 0x8Bu && fb[k + 5] == 0x1Du &&
                        fb[k + 10] == 0x89u && fb[k + 11] == 0x5Du && fb[k + 12] == 0x50u &&
                        fb[k + 13] == 0x8Bu && fb[k + 14] == 0x3Du) {
                        out_wk.e34_max_g = read_rip_data(fb, db, k + 6u);
                        out_wk.e34_min_g = read_rip_data(fb, db, k + 15u);
                    }
                    if (!out_wk.upd_tot_dev_e34_fn && k >= 5u && fb[k - 5u] == 0xE8u &&
                        std::memcmp(fb + k, kPatE34Cmp, sizeof(kPatE34Cmp)) == 0) {
                        out_wk.upd_tot_dev_e34_fn = read_rel32_call(fb, db, k - 5u);
                    }
                }
            }
        }
    }

    const uint32_t rva_rk = (SYM_kHookRefreshKnowledge < sym_rvas.size()) ? sym_rvas[SYM_kHookRefreshKnowledge] : 0u;
    if (rva_rk != 0u && out_wk.upd_tot_dev_fn != 0u) {
        uint32_t rb = 0, re = 0;
        if (pe.LookupFunction(rva_rk, rb, re) && re > rb + 64u) {
            const uint8_t* fb = pe.RvaToPtr(rb, re - rb);
            const size_t fsz = static_cast<size_t>(re - rb);
            if (fb) {
                for (size_t k = 0; k + 22u <= fsz; ++k) {
                    if (fb[k] == 0xB2u && fb[k + 1] == 0x01u &&
                        fb[k + 2] == 0x48u && fb[k + 3] == 0x8Bu && fb[k + 4] == 0xCFu && fb[k + 5] == 0xE8u &&
                        fb[k + 10] == 0x48u && fb[k + 11] == 0x8Du && fb[k + 12] == 0x8Fu &&
                        fb[k + 13] == 0xC0u && fb[k + 14] == 0x28u && fb[k + 15] == 0x00u && fb[k + 16] == 0x00u &&
                        fb[k + 17] == 0xE8u) {
                        const uint32_t c1 = read_rel32_call(fb, rb, k + 5u);
                        const uint32_t c2 = read_rel32_call(fb, rb, k + 17u);
                        if (c1 == out_wk.upd_tot_dev_fn && c2 != 0u) {
                            out_wk.rk_dev_mod_fn = c2;
                            break;
                        }
                    }
                }
            }
        }
    }
    if (out_wk.rk_dev_mod_fn != 0u) {
        uint32_t mb = 0, me = 0;
        if (pe.LookupFunction(out_wk.rk_dev_mod_fn, mb, me) && me > mb + 64u) {
            const uint8_t* fb = pe.RvaToPtr(mb, me - mb);
            const size_t fsz = static_cast<size_t>(me - mb);
            if (fb) {
                for (size_t k = 0; k + 13u <= fsz; ++k) {
                    if (fb[k] == 0x48u && fb[k + 1] == 0x8Bu && fb[k + 2] == 0x05u &&
                        fb[k + 7] == 0x8Bu && fb[k + 8] == 0x90u &&
                        fb[k + 9] == 0xB4u && fb[k + 10] == 0xAEu && fb[k + 11] == 0x00u && fb[k + 12] == 0x00u) {
                        out_wk.mod_def_table_g = read_rip_data(fb, mb, k + 3u);
                        break;
                    }
                }
            }
        }
    }

    const uint32_t rva_add_cmod_eff = (SYM_kVHookAddCtryModEff_fn < sym_rvas.size()) ? sym_rvas[SYM_kVHookAddCtryModEff_fn] : 0u;
    if (rva_add_cmod_eff != 0u) {
        uint32_t ab = 0, ae = 0;
        if (pe.LookupFunction(rva_add_cmod_eff, ab, ae) && ae > ab + 64u) {
            const uint8_t* fb = pe.RvaToPtr(ab, ae - ab);
            const size_t fsz = static_cast<size_t>(ae - ab);
            static constexpr uint8_t kPatAddCModCall[] = {
                0xC6, 0x44, 0x24, 0x28, 0x01, 0x88, 0x44, 0x24, 0x20,
                0x45, 0x8B, 0x47, 0x38, 0x49, 0x8B, 0x57, 0x40, 0x48, 0x8B, 0xCF, 0xE8
            };
            uint32_t wrap_fn = 0u;
            if (fb) {
                for (size_t k = 0; k + sizeof(kPatAddCModCall) + 4u <= fsz; ++k) {
                    if (fb[k] == 0xC6u && std::memcmp(fb + k, kPatAddCModCall, sizeof(kPatAddCModCall)) == 0) {
                        wrap_fn = read_rel32_call(fb, ab, k + sizeof(kPatAddCModCall) - 1u);
                        break;
                    }
                }
            }
            if (wrap_fn != 0u) {
                uint32_t wb = 0, we = 0;
                if (pe.LookupFunction(wrap_fn, wb, we) && we > wb + 32u) {
                    static constexpr uint8_t kPatAdd1F0Call[] = {
                        0x41, 0xB0, 0x01, 0x48, 0x8B, 0xD0, 0x48, 0x8B, 0xCF, 0xE8
                    };
                    auto scan_for_add1f0 = [&](uint32_t fn_rva) -> uint32_t {
                        uint32_t fb_b = 0, fb_e = 0;
                        if (!pe.LookupFunction(fn_rva, fb_b, fb_e) || fb_e <= fb_b + 32u) return 0u;
                        const uint8_t* ptr = pe.RvaToPtr(fb_b, fb_e - fb_b);
                        const size_t sz = static_cast<size_t>(fb_e - fb_b);
                        if (!ptr) return 0u;
                        for (size_t k = 0; k + sizeof(kPatAdd1F0Call) + 4u <= sz; ++k) {
                            if (ptr[k] == 0x41u && std::memcmp(ptr + k, kPatAdd1F0Call, sizeof(kPatAdd1F0Call)) == 0) {
                                return read_rel32_call(ptr, fb_b, k + sizeof(kPatAdd1F0Call) - 1u);
                            }
                        }
                        return 0u;
                    };
                    out_wl.ctry_add_mod_list_fn = scan_for_add1f0(wrap_fn);
                    if (!out_wl.ctry_add_mod_list_fn) {
                        std::vector<uint32_t> wcallees;
                        EnumDirectCallees(pe, wb, we, wcallees);
                        for (uint32_t sub : wcallees) {
                            const uint32_t hit = scan_for_add1f0(sub);
                            if (hit) { out_wl.ctry_add_mod_list_fn = hit; break; }
                        }
                    }
                }
            }
        }
    }

    const uint32_t rva_eff_src_prov = (SYM_RVA_EffGetSrcProvId < sym_rvas.size()) ? sym_rvas[SYM_RVA_EffGetSrcProvId] : 0u;
    if (rva_eff_src_prov != 0u) {
        uint32_t eb = 0, ee = 0;
        if (pe.LookupFunction(rva_eff_src_prov, eb, ee) && ee > eb + 64u) {
            const uint8_t* fb = pe.RvaToPtr(eb, ee - eb);
            const size_t fsz = static_cast<size_t>(ee - eb);
            static constexpr uint8_t kPatTokStrCall[] = { 0x8B, 0x49, 0x30, 0x81, 0xF9, 0x65, 0x01, 0x00, 0x00 };
            if (fb) {
                for (size_t k = 0; k + sizeof(kPatTokStrCall) + 7u <= fsz; ++k) {
                    if (fb[k] == 0x8Bu && std::memcmp(fb + k, kPatTokStrCall, sizeof(kPatTokStrCall)) == 0 &&
                        fb[k + 9u] == 0x74u && fb[k + 11u] == 0xE8u) {
                        out_wl.token_to_str_fn = read_rel32_call(fb, eb, k + 11u);
                        break;
                    }
                }
            }
        }
    }

    const uint32_t rva_set_owner = (SYM_kHookProvSetOwner < sym_rvas.size()) ? sym_rvas[SYM_kHookProvSetOwner] : 0u;
    if (rva_set_owner != 0u) {
        uint32_t sb = 0, se = 0;
        if (pe.LookupFunction(rva_set_owner, sb, se) && se > sb + 64u) {
            static constexpr uint8_t kPatCoalBody[] = { 0x49, 0x03, 0x9D, 0xB0, 0x21, 0x00, 0x00 };
            static constexpr uint8_t kPatCoalFbk[]  = { 0x49, 0x03, 0x9D, 0xB0, 0x21, 0x00, 0x00, 0xEB, 0x08, 0xE8 };
            static constexpr uint8_t kPatCoalPush[] = { 0x4C, 0x8D, 0x44, 0x24, 0x50, 0x48, 0x8B, 0xCE, 0xE8 };
            std::vector<uint32_t> callees;
            callees.reserve(48);
            EnumDirectCallees(pe, sb, se, callees);
            for (uint32_t cand : callees) {
                if (!pe.IsTextRva(cand, 0x160u)) continue;
                const uint8_t* cf = pe.RvaToPtr(cand, 0x160u);
                if (cf && ContainsBytes(cf, 0x160u, kPatCoalBody, sizeof(kPatCoalBody))) {
                    out_wl.upd_coal_targets_fn = cand;
                    for (size_t k = 0; k + 14u <= 0x160u; ++k) {
                        if (!out_wl.coal_fbk_b60b80_fn && cf[k] == 0x49u &&
                            std::memcmp(cf + k, kPatCoalFbk, sizeof(kPatCoalFbk)) == 0) {
                            out_wl.coal_fbk_b60b80_fn = read_rel32_call(cf, cand, k + sizeof(kPatCoalFbk) - 1u);
                        }
                        if (!out_wl.vec_push_ptr_cc220_fn && cf[k] == 0x4Cu &&
                            std::memcmp(cf + k, kPatCoalPush, sizeof(kPatCoalPush)) == 0) {
                            out_wl.vec_push_ptr_cc220_fn = read_rel32_call(cf, cand, k + sizeof(kPatCoalPush) - 1u);
                        }
                    }
                    break;
                }
            }
        }
    }

    const uint32_t rva_cm_loop = (SYM_RVA_CalcMod_LoopSite < sym_rvas.size()) ? sym_rvas[SYM_RVA_CalcMod_LoopSite] : 0u;
    if (rva_cm_loop != 0u) {
        const uint32_t cm_root = sig_engine::ResolveRootFunctionRva(pe, rva_cm_loop);
        uint32_t cb = 0, ce = 0;
        if (cm_root && pe.LookupFunction(cm_root, cb, ce) && ce > cb + 64u) {
            const uint8_t* fb = pe.RvaToPtr(cb, ce - cb);
            const size_t fsz = static_cast<size_t>(ce - cb);
            static constexpr uint8_t kPatDiploCall[] = { 0x3B, 0xEA, 0x74, 0x08, 0x48, 0x8B, 0xCE, 0xE8 };
            if (fb) {
                for (size_t k = 0; k + sizeof(kPatDiploCall) + 4u <= fsz; ++k) {
                    if (fb[k] == 0x3Bu && std::memcmp(fb + k, kPatDiploCall, sizeof(kPatDiploCall)) == 0) {
                        out_wl.calc_diplo_rel_slots_fn = read_rel32_call(fb, cb, k + sizeof(kPatDiploCall) - 1u);
                        break;
                    }
                }
            }
        }
    }
    if (out_wl.calc_diplo_rel_slots_fn != 0u) {
        uint32_t db = 0, de = 0;
        if (pe.LookupFunction(out_wl.calc_diplo_rel_slots_fn, db, de) && de > db + 32u) {
            const uint8_t* fb = pe.RvaToPtr(db, de - db);
            const size_t fsz = static_cast<size_t>(de - db);
            static constexpr uint8_t kPatCountsCall[] = { 0x48, 0x8D, 0x0C, 0xD1, 0x33, 0xD2, 0xE8 };
            if (fb) {
                for (size_t k = 0; k + sizeof(kPatCountsCall) + 4u <= fsz; ++k) {
                    if (fb[k] == 0x48u && std::memcmp(fb + k, kPatCountsCall, sizeof(kPatCountsCall)) == 0) {
                        out_wl.counts_towards_rel_limit_fn = read_rel32_call(fb, db, k + sizeof(kPatCountsCall) - 1u);
                        break;
                    }
                }
            }
        }
    }

    const uint32_t rva_daily_sub = (SYM_kHookDailySub < sym_rvas.size()) ? sym_rvas[SYM_kHookDailySub] : 0u;
    if (rva_daily_sub != 0u) {
        uint32_t db = 0, de = 0;
        if (pe.LookupFunction(rva_daily_sub, db, de) && de > db + 64u) {
            const uint8_t* fb = pe.RvaToPtr(db, de - db);
            const size_t fsz = static_cast<size_t>(de - db);
            static constexpr uint8_t kPatUpdAct[] = { 0xB2, 0x01, 0x49, 0x8B, 0xCD, 0xE8 };
            static constexpr uint8_t kPatUpdActBody[] = { 0x89, 0xB9, 0x14, 0x1D, 0x00, 0x00 };
            if (fb) {
                for (size_t k = 0; k + sizeof(kPatUpdAct) + 4u <= fsz; ++k) {
                    if (fb[k] == 0xB2u && std::memcmp(fb + k, kPatUpdAct, sizeof(kPatUpdAct)) == 0) {
                        const uint32_t cand = read_rel32_call(fb, db, k + sizeof(kPatUpdAct) - 1u);
                        uint32_t ub = 0, ue = 0;
                        if (cand && pe.LookupFunction(cand, ub, ue) && ub == cand && ue > ub + 32u) {
                            const uint8_t* uf = pe.RvaToPtr(ub, ue - ub);
                            if (uf && ContainsBytes(uf, static_cast<size_t>(ue - ub), kPatUpdActBody, sizeof(kPatUpdActBody))) {
                                out_wl.upd_active_countries_fn = cand;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    if (out_wl.ai_build_buildings_fn != 0u && pe.IsTextRva(out_wl.ai_build_buildings_fn, 0x600u)) {
        static constexpr uint8_t kPatCntBldPre[] = { 0x45, 0x84, 0xFF, 0x75, 0x77, 0x49, 0x8B, 0xCD, 0xE8 };
        std::vector<uint32_t> acallees;
        acallees.reserve(64);
        EnumDirectCallees(pe, out_wl.ai_build_buildings_fn, out_wl.ai_build_buildings_fn + 0x600u, acallees);
        for (uint32_t cand : acallees) {
            uint32_t cb = 0, ce = 0;
            if (!pe.LookupFunction(cand, cb, ce) || cb != cand || ce <= cb + 64u) continue;
            const uint8_t* cf = pe.RvaToPtr(cb, ce - cb);
            const size_t csz = static_cast<size_t>(ce - cb);
            if (!cf) continue;
            for (size_t k = 0; k + sizeof(kPatCntBldPre) + 7u <= csz; ++k) {
                if (cf[k] == 0x45u && std::memcmp(cf + k, kPatCntBldPre, sizeof(kPatCntBldPre)) == 0 &&
                    cf[k + 13u] == 0x44u && cf[k + 14u] == 0x3Bu && cf[k + 15u] == 0xD0u) {
                    out_wl.count_prov_buildings_fn = read_rel32_call(cf, cb, k + sizeof(kPatCntBldPre) - 1u);
                    break;
                }
            }
            if (out_wl.count_prov_buildings_fn != 0u) break;
        }
    }

    const uint32_t rva_rk_fast = (SYM_RVA_RK_OuterFastSite < sym_rvas.size()) ? sym_rvas[SYM_RVA_RK_OuterFastSite] : 0u;
    if (rva_rk_fast != 0u && pe.IsTextRva(rva_rk_fast, 0x200u)) {
        const uint8_t* fb = pe.RvaToPtr(rva_rk_fast, 0x200u);
        static constexpr uint8_t kPatPush1950[] = { 0x48, 0x8D, 0x54, 0x24, 0x30, 0x48, 0x8D, 0x8F, 0x50, 0x19, 0x00, 0x00, 0xE8 };
        if (fb) {
            for (size_t k = 0; k + sizeof(kPatPush1950) + 4u <= 0x200u; ++k) {
                if (fb[k] == 0x48u && std::memcmp(fb + k, kPatPush1950, sizeof(kPatPush1950)) == 0) {
                    out_wl.clist_push_tag_fn = read_rel32_call(fb, rva_rk_fast, k + sizeof(kPatPush1950) - 1u);
                    break;
                }
            }
        }
    }

    const uint32_t rva_tbl36 = (SYM_RVA_Tbl_ProvCalc36 < sym_rvas.size()) ? sym_rvas[SYM_RVA_Tbl_ProvCalc36] : 0u;
    if (rva_tbl36 != 0u && pe.IsRdataRva(rva_tbl36, 36u * 8u)) {
        const auto* tbl36 = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(rva_tbl36, 36u * 8u));
        if (tbl36) {
            const uint64_t pb = pe.ptr_base;
            if (tbl36[26] >= pb && pe.IsTextRva(static_cast<uint32_t>(tbl36[26] - pb), 16u)) {
                out_wl.prov_calc_s26_fn = static_cast<uint32_t>(tbl36[26] - pb);
            }
            if (tbl36[33] >= pb && pe.IsTextRva(static_cast<uint32_t>(tbl36[33] - pb), 16u)) {
                out_wl.prov_calc_s33_fn = static_cast<uint32_t>(tbl36[33] - pb);
                uint32_t sb = 0, se = 0;
                if (pe.LookupFunction(out_wl.prov_calc_s33_fn, sb, se) && se > sb + 32u) {
                    const uint8_t* sf = pe.RvaToPtr(sb, se - sb);
                    const size_t ssz = static_cast<size_t>(se - sb);
                    static constexpr uint8_t kPatS33Callee[] = { 0x4C, 0x8B, 0xC0, 0x48, 0x8D, 0x54, 0x24, 0x40, 0x48, 0x8B, 0xCB, 0xE8 };
                    if (sf) {
                        for (size_t k = 0; k + sizeof(kPatS33Callee) + 4u <= ssz; ++k) {
                            if (sf[k] == 0x4Cu && std::memcmp(sf + k, kPatS33Callee, sizeof(kPatS33Callee)) == 0) {
                                out_wl.s33_a07320_fn = read_rel32_call(sf, sb, k + sizeof(kPatS33Callee) - 1u);
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    const uint32_t rva_mon_cser = (SYM_kHookCtryMonthlySerial < sym_rvas.size()) ? sym_rvas[SYM_kHookCtryMonthlySerial] : 0u;
    if (rva_mon_cser != 0u) {
        uint32_t mb = 0, me = 0;
        if (pe.LookupFunction(rva_mon_cser, mb, me) && me > mb + 0x100u) {
            const uint8_t* mf = pe.RvaToPtr(mb, me - mb);
            const size_t msz = static_cast<size_t>(me - mb);
            static constexpr uint8_t kPatMonAgr[] = {
                0x49, 0x8D, 0xBC, 0x24, 0xF8, 0x14, 0x00, 0x00, 0x48, 0x8B, 0xCF, 0xE8
            };
            if (mf) {
                for (size_t k = 0; k + sizeof(kPatMonAgr) + 4u <= msz; ++k) {
                    if (mf[k] == 0x49u && std::memcmp(mf + k, kPatMonAgr, sizeof(kPatMonAgr)) == 0) {
                        out_wm.diplo_mon_agreements_fn = read_rel32_call(mf, mb, k + sizeof(kPatMonAgr) - 1u);
                        break;
                    }
                }
            }
            static constexpr uint8_t kPatAddArmy[] = { 0x44, 0x8B, 0x81, 0x40, 0x0E, 0x00, 0x00, 0x44, 0x03, 0xC2 };
            static constexpr uint8_t kPatAddNavy[] = { 0x44, 0x8B, 0x81, 0x44, 0x0E, 0x00, 0x00, 0x44, 0x03, 0xC2 };
            std::vector<uint32_t> mcallees;
            mcallees.reserve(128);
            EnumDirectCallees(pe, mb, me, mcallees);
            for (uint32_t cand : mcallees) {
                if (!pe.IsTextRva(cand, 0x24u)) continue;
                const uint8_t* cf = pe.RvaToPtr(cand, 0x24u);
                if (!cf) continue;
                if (!out_wm.set_army_trad_fn && ContainsBytes(cf, 0x20u, kPatAddArmy, sizeof(kPatAddArmy))) {
                    for (size_t j = 10u; j + 5u <= 0x24u; ++j) {
                        if (cf[j] == 0xE8u) {
                            out_wm.set_army_trad_fn = read_rel32_call(cf, cand, j);
                            break;
                        }
                    }
                } else if (!out_wm.set_navy_trad_fn && ContainsBytes(cf, 0x20u, kPatAddNavy, sizeof(kPatAddNavy))) {
                    for (size_t j = 10u; j + 5u <= 0x24u; ++j) {
                        if (cf[j] == 0xE8u) {
                            out_wm.set_navy_trad_fn = read_rel32_call(cf, cand, j);
                            break;
                        }
                    }
                }
                if (out_wm.set_army_trad_fn && out_wm.set_navy_trad_fn) break;
            }
        }
    }
    if (out_wm.set_army_trad_fn && out_wm.set_navy_trad_fn) {
        auto extract_rk_dirty = [&](uint32_t fn_rva, uint32_t& out_d, uint32_t& out_r) {
            out_d = 0u; out_r = 0u;
            uint32_t fb = 0, fe = 0;
            if (!pe.LookupFunction(fn_rva, fb, fe) || fe <= fb + 0x50u) return;
            const uint8_t* pfn = pe.RvaToPtr(fb, fe - fb);
            const size_t fsz = static_cast<size_t>(fe - fb);
            if (!pfn) return;
            for (size_t k = 0; k + 21u <= fsz; ++k) {
                if (pfn[k] == 0xC6u && pfn[k + 1u] == 0x87u && pfn[k + 6u] == 0x01u &&
                    pfn[k + 7u] == 0x48u && pfn[k + 8u] == 0x8Du && pfn[k + 9u] == 0x05u &&
                    pfn[k + 14u] == 0x48u && pfn[k + 15u] == 0x89u && pfn[k + 16u] == 0x87u) {
                    std::memcpy(&out_d, pfn + k + 2u, 4);
                    std::memcpy(&out_r, pfn + k + 17u, 4);
                    return;
                }
            }
        };
        uint32_t d1 = 0, r1 = 0, d2 = 0, r2 = 0;
        extract_rk_dirty(out_wm.set_army_trad_fn, d1, r1);
        extract_rk_dirty(out_wm.set_navy_trad_fn, d2, r2);
        if (d1 != 0u && d1 == d2 && r1 != 0u && r1 == r2) {
            out_wm.off_ctry_rk_dirty  = d1;
            out_wm.off_ctry_rk_reason = r1;
        }
    }

    const uint32_t rva_cm_tbl120 = (SYM_RVA_CalcMod_SlotTable120 < sym_rvas.size()) ? sym_rvas[SYM_RVA_CalcMod_SlotTable120] : 0u;
    if (rva_cm_tbl120 != 0u && pe.IsRdataRva(rva_cm_tbl120, 52u * 8u)) {
        const auto* tbl120 = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(rva_cm_tbl120, 52u * 8u));
        if (tbl120) {
            const uint64_t pb = pe.ptr_base;
            auto extract_smod_off = [&](uint64_t fn_va, uint32_t exp_ctry_off) -> uint32_t {
                if (fn_va < pb) return 0u;
                const uint32_t frva = static_cast<uint32_t>(fn_va - pb);
                if (!pe.IsTextRva(frva, 0x80u)) return 0u;
                const uint8_t* fp = pe.RvaToPtr(frva, 0x80u);
                if (!fp) return 0u;
                uint32_t smod_off = 0u;
                bool saw_ctry_off = false;
                for (size_t k = 0; k + 7u <= 0x80u; ++k) {
                    if (!smod_off && fp[k] == 0x48u && fp[k + 1u] == 0x8Bu && fp[k + 2u] == 0xB0u) {
                        std::memcpy(&smod_off, fp + k + 3u, 4);
                    }
                    if (fp[k] == 0x48u && fp[k + 1u] == 0x63u && fp[k + 2u] == 0x88u) {
                        uint32_t co = 0u;
                        std::memcpy(&co, fp + k + 3u, 4);
                        if (co == exp_ctry_off) saw_ctry_off = true;
                    }
                }
                return saw_ctry_off ? smod_off : 0u;
            };
            out_wm.off_smod_army_trad = extract_smod_off(tbl120[49], 0xE40u);
            out_wm.off_smod_navy_trad = extract_smod_off(tbl120[50], 0xE44u);
        }
    }

    const uint32_t rva_rk_fn = (SYM_kHookRefreshKnowledge < sym_rvas.size()) ? sym_rvas[SYM_kHookRefreshKnowledge] : 0u;
    const uint32_t rva_cm_fn = (SYM_kHookCountryCalcMod < sym_rvas.size()) ? sym_rvas[SYM_kHookCountryCalcMod] : 0u;
    if (rva_daily_sub != 0u && rva_rk_fn != 0u && rva_cm_fn != 0u) {
        uint32_t db = 0, de = 0;
        if (pe.LookupFunction(rva_daily_sub, db, de) && de > db + 0x100u) {
            std::vector<uint32_t> dcallees;
            dcallees.reserve(64);
            EnumDirectCallees(pe, db, de, dcallees);
            for (uint32_t sub : dcallees) {
                if (out_wm.daily_flush_site != 0u) break;
                uint32_t sb = 0, se = 0;
                if (!pe.LookupFunction(sub, sb, se) || sb != sub || se <= sb + 0x60u || (se - sb) > 0x400u) continue;
                std::vector<uint32_t> scallees;
                scallees.reserve(24);
                EnumDirectCallees(pe, sb, se, scallees);
                for (uint32_t cand : scallees) {
                    uint32_t cb = 0, ce = 0;
                    if (!pe.LookupFunction(cand, cb, ce) || cb != cand || (ce - cb) < 0x1800u || (ce - cb) > 0x5000u) continue;
                    const uint8_t* cf = pe.RvaToPtr(cb, ce - cb);
                    const size_t csz = static_cast<size_t>(ce - cb);
                    if (!cf) continue;
                    for (size_t k = 0; k + 0x60u <= csz; ++k) {
                        if (cf[k] == 0xE8u && read_rel32_call(cf, cb, k) == rva_rk_fn) {
                            if (cf[k + 5u] == 0x45u && cf[k + 6u] == 0x33u && cf[k + 7u] == 0xC0u &&
                                cf[k + 8u] == 0x48u && cf[k + 9u] == 0x8Du && cf[k + 10u] == 0x15u &&
                                cf[k + 18u] == 0xE8u && read_rel32_call(cf, cb, k + 18u) == rva_cm_fn) {
                                int32_t rel_str = 0;
                                std::memcpy(&rel_str, cf + k + 11u, 4);
                                out_wm.daily_reason_str = static_cast<uint32_t>(
                                    static_cast<int64_t>(cb + k + 15u) + static_cast<int64_t>(rel_str));
                                for (size_t j = k + 23u; j + 16u <= k + 0x60u; ++j) {
                                    if (!out_wm.cached_data_upd_fn &&
                                        cf[j] == 0x49u && cf[j + 1u] == 0x8Bu && cf[j + 2u] == 0x8Eu && cf[j + 7u] == 0xE8u) {
                                        std::memcpy(&out_wm.off_ctry_cached_data, cf + j + 3u, 4);
                                        out_wm.cached_data_upd_fn = read_rel32_call(cf, cb, j + 7u);
                                    }
                                    if (!out_wm.daily_flush_site &&
                                        cf[j] == 0x41u && cf[j + 1u] == 0x80u && cf[j + 2u] == 0xBEu &&
                                        cf[j + 7u] == 0x00u && cf[j + 8u] == 0x74u && cf[j + 9u] == 0x08u) {
                                        out_wm.daily_flush_site = cb + static_cast<uint32_t>(j);
                                    }
                                }
                                break;
                            }
                        }
                    }
                    if (out_wm.daily_flush_site != 0u) break;
                }
            }
        }
    }

    if (rva_rk_fn != 0u) {
        uint32_t rb = 0, re = 0;
        if (pe.LookupFunction(rva_rk_fn, rb, re) && re > rb + 0x1000u) {
            const uint8_t* rf = pe.RvaToPtr(rb, re - rb);
            const size_t rsz_fn = static_cast<size_t>(re - rb);
            if (rf) {
                static constexpr uint8_t kPatBorderDiv[] = {
                    0x8B, 0x4C, 0x24, 0x48, 0x85, 0xC9, 0x7E, 0x51, 0x45, 0x8B, 0xDC, 0x48, 0x8B, 0x1D
                };
                static constexpr uint8_t kPatZero1C38[] = {
                    0x48, 0x8D, 0x97, 0x38, 0x1C, 0x00, 0x00, 0x48, 0x8B, 0x87, 0x40, 0x1C, 0x00, 0x00
                };
                static constexpr uint8_t kPatZero1C38Exit[] = {
                    0x4C, 0x89, 0xB7, 0x70, 0x1C, 0x00, 0x00
                };
                static constexpr uint8_t kPatZero2060[] = {
                    0x48, 0x8B, 0x87, 0x60, 0x20, 0x00, 0x00, 0x48, 0x8B, 0x8F, 0x68, 0x20, 0x00, 0x00
                };
                static constexpr uint8_t kPatZero2060Exit[] = {
                    0x48, 0x8B, 0x87, 0x28, 0x12, 0x00, 0x00, 0x48, 0x89, 0x87, 0x20, 0x21, 0x00, 0x00
                };
                for (size_t k = 0; k + 24u <= rsz_fn; ++k) {
                    if (!out_wm.rk_border_div_start && rf[k] == 0x8Bu &&
                        std::memcmp(rf + k, kPatBorderDiv, sizeof(kPatBorderDiv)) == 0) {
                        out_wm.rk_border_div_start = rb + static_cast<uint32_t>(k + 8u);
                        out_wm.rk_border_div_exit  = rb + static_cast<uint32_t>(k + 8u + 0x51u);
                    }
                    if (!out_wm.rk_zero_1c38_start && rf[k] == 0x48u &&
                        std::memcmp(rf + k, kPatZero1C38, sizeof(kPatZero1C38)) == 0) {
                        out_wm.rk_zero_1c38_start = rb + static_cast<uint32_t>(k);
                        for (size_t j = k + 0x40u; j + sizeof(kPatZero1C38Exit) <= rsz_fn && j < k + 0xB0u; ++j) {
                            if (rf[j] == 0x4Cu && std::memcmp(rf + j, kPatZero1C38Exit, sizeof(kPatZero1C38Exit)) == 0) {
                                out_wm.rk_zero_1c38_exit = rb + static_cast<uint32_t>(j);
                                break;
                            }
                        }
                    }
                    if (!out_wm.rk_zero_2060_start && rf[k] == 0x48u &&
                        std::memcmp(rf + k, kPatZero2060, sizeof(kPatZero2060)) == 0) {
                        out_wm.rk_zero_2060_start = rb + static_cast<uint32_t>(k);
                        for (size_t j = k + 0x50u; j + sizeof(kPatZero2060Exit) <= rsz_fn && j < k + 0xC0u; ++j) {
                            if (rf[j] == 0x48u && std::memcmp(rf + j, kPatZero2060Exit, sizeof(kPatZero2060Exit)) == 0) {
                                out_wm.rk_zero_2060_exit = rb + static_cast<uint32_t>(j);
                                break;
                            }
                        }
                    }
                }
                static constexpr uint8_t kPatAddBorder[] = { 0x48, 0x8D, 0x8B, 0x90, 0x1A, 0x00, 0x00 };
                std::vector<uint32_t> rcallees;
                rcallees.reserve(64);
                EnumDirectCallees(pe, rb, re, rcallees);
                for (uint32_t cand : rcallees) {
                    uint32_t ab = 0, ae = 0;
                    if (!pe.LookupFunction(cand, ab, ae) || ab != cand || (ae - ab) < 0x180u || (ae - ab) > 0x600u) continue;
                    const uint8_t* af = pe.RvaToPtr(ab, ae - ab);
                    if (af && ContainsBytes(af, static_cast<size_t>(ae - ab), kPatAddBorder, sizeof(kPatAddBorder))) {
                        out_wm.add_border_prov_fn = cand;
                        break;
                    }
                }
            }
        }
    }

    const uint32_t rva_eff_src_ctry = (SYM_RVA_EffGetSrcCountry < sym_rvas.size()) ? sym_rvas[SYM_RVA_EffGetSrcCountry] : 0u;
    if (rva_eff_src_ctry != 0u) {
        uint32_t eb = 0, ee = 0;
        if (pe.LookupFunction(rva_eff_src_ctry, eb, ee) && ee > eb + 0x180u) {
            const uint8_t* ef = pe.RvaToPtr(eb, ee - eb);
            const size_t esz = static_cast<size_t>(ee - eb);
            if (ef) {
                for (size_t k = 0; k + 24u <= esz; ++k) {
                    if (ef[k] == 0x66u && ef[k + 1u] == 0x83u && ef[k + 2u] == 0x7Eu && ef[k + 3u] == 0x34u &&
                        ef[k + 4u] == 0x00u && ef[k + 13u] == 0xE8u) {
                        out_wm.eff_resolve_et_fn = read_rel32_call(ef, eb, k + 13u);
                        break;
                    }
                }
            }
        }
    }
    if (out_wm.eff_resolve_et_fn != 0u) {
        uint32_t tb = 0, te = 0;
        if (pe.LookupFunction(out_wm.eff_resolve_et_fn, tb, te) && te > tb + 0x40u) {
            const uint8_t* tf = pe.RvaToPtr(tb, te - tb);
            const size_t tsz_fn = static_cast<size_t>(te - tb);
            if (tf) {
                for (size_t k = 0; k + 14u <= tsz_fn; ++k) {
                    if (tf[k] == 0x48u && tf[k + 1u] == 0x8Bu && tf[k + 2u] == 0x3Du &&
                        tf[k + 7u] == 0x48u && tf[k + 8u] == 0x8Du && tf[k + 9u] == 0x1Du) {
                        int32_t r_nm = 0, r_em = 0;
                        std::memcpy(&r_nm, tf + k + 3u, 4);
                        std::memcpy(&r_em, tf + k + 10u, 4);
                        out_wm.g_et_names     = static_cast<uint32_t>(static_cast<int64_t>(tb + k + 7u) + static_cast<int64_t>(r_nm));
                        out_wm.g_et_empty_str = static_cast<uint32_t>(static_cast<int64_t>(tb + k + 14u) + static_cast<int64_t>(r_em));
                        break;
                    }
                }
            }
        }
    }

    if (out_wl.counts_towards_rel_limit_fn != 0u) {
        uint32_t cb = 0, ce = 0;
        if (pe.LookupFunction(out_wl.counts_towards_rel_limit_fn, cb, ce) && ce > cb + 0x40u) {
            const uint8_t* cf = pe.RvaToPtr(cb, ce - cb);
            const size_t csz = static_cast<size_t>(ce - cb);
            static constexpr uint8_t kPatHasAll[] = { 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9, 0x40, 0x32, 0xF6, 0xE8 };
            if (cf) {
                for (size_t k = 0; k + sizeof(kPatHasAll) + 4u <= csz; ++k) {
                    if (cf[k] == 0x48u && std::memcmp(cf + k, kPatHasAll, sizeof(kPatHasAll)) == 0) {
                        out_wm.rel_has_alliance_fn = read_rel32_call(cf, cb, k + sizeof(kPatHasAll) - 1u);
                        break;
                    }
                }
            }
        }
    }

    auto read_vtbl_slot6 = [&](uint32_t vtbl_rva) -> uint32_t {
        if (!vtbl_rva || !pe.IsRdataRva(vtbl_rva + 0x30u, 8u)) return 0u;
        const auto* p6 = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(vtbl_rva + 0x30u, 8u));
        if (!p6 || *p6 < pe.ptr_base) return 0u;
        const uint32_t frva = static_cast<uint32_t>(*p6 - pe.ptr_base);
        return pe.IsTextRva(frva, 16u) ? frva : 0u;
    };
    out_wm.fn_trig_is_part_hre = read_vtbl_slot6(out_wj.is_part_hre_vtbl);
    const uint32_t rva_vtbl_cult = (SYM_RVA_Vtbl_TrigCulture < sym_rvas.size()) ? sym_rvas[SYM_RVA_Vtbl_TrigCulture] : 0u;
    out_wm.fn_trig_culture     = read_vtbl_slot6(rva_vtbl_cult);

    if (out_wm.cached_data_upd_fn != 0u) {
        uint32_t ub = 0, ue = 0;
        if (pe.LookupFunction(out_wm.cached_data_upd_fn, ub, ue) && ue > ub + 16u) {
            const uint8_t* uf = pe.RvaToPtr(ub, ue - ub);
            const size_t usz = static_cast<size_t>(ue - ub);
            uint32_t upd_cbs_fn = 0u;
            if (uf) {
                for (size_t k = 0; k + 9u <= usz; ++k) {
                    if (uf[k] == 0x4Cu && uf[k + 1u] == 0x8Bu && uf[k + 2u] == 0xC2u &&
                        uf[k + 3u] == 0xB2u && uf[k + 4u] == 0x01u && uf[k + 5u] == 0xE8u) {
                        upd_cbs_fn = read_rel32_call(uf, ub, k + 5u);
                        break;
                    }
                }
            }
            uint32_t cb_impl_fn = 0u;
            if (upd_cbs_fn != 0u) {
                uint32_t cb = 0, ce = 0;
                if (pe.LookupFunction(upd_cbs_fn, cb, ce) && ce > cb + 0x100u) {
                    const uint8_t* cf = pe.RvaToPtr(cb, ce - cb);
                    const size_t csz = static_cast<size_t>(ce - cb);
                    static constexpr uint8_t kPatCbImpl[] = { 0x44, 0x8B, 0xC0, 0x8B, 0xD3, 0x48, 0x8B, 0xCE, 0xE8 };
                    if (cf) {
                        for (size_t k = 0; k + sizeof(kPatCbImpl) + 4u <= csz; ++k) {
                            if (cf[k] == 0x44u && std::memcmp(cf + k, kPatCbImpl, sizeof(kPatCbImpl)) == 0) {
                                cb_impl_fn = read_rel32_call(cf, cb, k + sizeof(kPatCbImpl) - 1u);
                                break;
                            }
                        }
                    }
                }
            }
            if (cb_impl_fn != 0u) {
                uint32_t ib = 0, ie = 0;
                if (pe.LookupFunction(cb_impl_fn, ib, ie) && ie > ib + 0x200u) {
                    const uint8_t* iff = pe.RvaToPtr(ib, ie - ib);
                    const size_t isz = static_cast<size_t>(ie - ib);
                    static constexpr uint8_t kPatGetValidCb[] = { 0x49, 0x8B, 0x54, 0x24, 0x10, 0x49, 0x8D, 0x4C, 0x24, 0x20, 0xE8 };
                    if (iff) {
                        for (size_t k = 0; k + sizeof(kPatGetValidCb) + 4u <= isz; ++k) {
                            if (iff[k] == 0x49u && std::memcmp(iff + k, kPatGetValidCb, sizeof(kPatGetValidCb)) == 0) {
                                out_wn.fn_get_valid_cbs = read_rel32_call(iff, ib, k + sizeof(kPatGetValidCb) - 1u);
                                break;
                            }
                        }
                    }
                }
            }
            if (out_wn.fn_get_valid_cbs != 0u) {
                uint32_t gb = 0, ge = 0;
                if (pe.LookupFunction(out_wn.fn_get_valid_cbs, gb, ge) && ge > gb + 0x100u) {
                    const uint8_t* gf = pe.RvaToPtr(gb, ge - gb);
                    const size_t gsz = static_cast<size_t>(ge - gb);
                    if (gf) {
                        for (size_t k = 0; k + 5u <= 0x60u && k + 5u <= gsz; ++k) {
                            if (gf[k] == 0xE8u) {
                                out_wn.fn_get_db_1f9210 = read_rel32_call(gf, gb, k);
                                break;
                            }
                        }
                        static constexpr uint8_t kPatPushTag[] = { 0x4C, 0x8D, 0x45, 0x68, 0xE8 };
                        for (size_t k = 0; k + sizeof(kPatPushTag) + 4u <= gsz; ++k) {
                            if (gf[k] == 0x4Cu && std::memcmp(gf + k, kPatPushTag, sizeof(kPatPushTag)) == 0) {
                                out_wn.fn_vec_push_tag_dfde0 = read_rel32_call(gf, gb, k + sizeof(kPatPushTag) - 1u);
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    const uint32_t rva_ig_idle = (SYM_kHookInGameIdle < sym_rvas.size()) ? sym_rvas[SYM_kHookInGameIdle] : 0u;
    if (rva_ig_idle != 0u) {
        uint32_t ib = 0, ie = 0;
        if (pe.LookupFunction(rva_ig_idle, ib, ie) && ie > ib + 0x100u) {
            static constexpr uint8_t kPatHreCmp1[] = { 0x3D, 0xC6, 0x28, 0x00, 0x00 };
            static constexpr uint8_t kPatHreCmp2[] = { 0x3D, 0x15, 0x39, 0x00, 0x00 };
            std::vector<uint32_t> icallees;
            icallees.reserve(128);
            EnumDirectCallees(pe, ib, ie, icallees);
            for (uint32_t cand : icallees) {
                uint32_t hb = 0, he = 0;
                if (!pe.LookupFunction(cand, hb, he) || hb != cand || (he - hb) < 0x300u || (he - hb) > 0x1800u) continue;
                const uint8_t* hf = pe.RvaToPtr(hb, he - hb);
                const size_t hsz = static_cast<size_t>(he - hb);
                if (hf && ContainsBytes(hf, hsz, kPatHreCmp1, sizeof(kPatHreCmp1)) &&
                    ContainsBytes(hf, hsz, kPatHreCmp2, sizeof(kPatHreCmp2))) {
                    out_wn.fn_hre_emperor_access = cand;
                    for (size_t k = 0; k + 12u <= hsz; ++k) {
                        if (hf[k] == 0x48u && hf[k + 1u] == 0x8Bu && hf[k + 2u] == 0xD7u && hf[k + 3u] == 0xE8u &&
                            hf[k + 8u] == 0x84u && hf[k + 9u] == 0xC0u && hf[k + 10u] == 0x0Fu && hf[k + 11u] == 0x85u) {
                            out_wn.fn_has_mil_acc_overlord = read_rel32_call(hf, hb, k + 3u);
                            break;
                        }
                    }
                    break;
                }
            }
        }
    }

    if (rva_mon_cser != 0u) {
        uint32_t mb = 0, me = 0;
        if (pe.LookupFunction(rva_mon_cser, mb, me) && me > mb + 0x100u) {
            static constexpr uint8_t kPatCoreDateInit[] = { 0xF8, 0x77, 0x9C, 0x02 };
            static constexpr uint8_t kPatCoreHist1[]    = { 0x3D, 0x41, 0x28, 0x00, 0x00 };
            static constexpr uint8_t kPatCoreHist2[]    = { 0x3D, 0xD1, 0x33, 0x00, 0x00 };
            std::vector<uint32_t> mcallees;
            mcallees.reserve(128);
            EnumDirectCallees(pe, mb, me, mcallees);
            for (uint32_t sub : mcallees) {
                if (out_wn.fn_get_last_core_act != 0u) break;
                uint32_t sb = 0, se = 0;
                if (!pe.LookupFunction(sub, sb, se) || sb != sub || (se - sb) < 0x200u || (se - sb) > 0x2000u) continue;
                const uint8_t* sf = pe.RvaToPtr(sb, se - sb);
                if (!sf || !ContainsBytes(sf, static_cast<size_t>(se - sb), kPatCoreDateInit, sizeof(kPatCoreDateInit))) continue;
                std::vector<uint32_t> scallees;
                scallees.reserve(64);
                EnumDirectCallees(pe, sb, se, scallees);
                for (uint32_t cand : scallees) {
                    if (!pe.IsTextRva(cand, 0x160u)) continue;
                    const uint8_t* cf = pe.RvaToPtr(cand, 0x160u);
                    if (cf && ContainsBytes(cf, 0x160u, kPatCoreHist1, sizeof(kPatCoreHist1)) &&
                        ContainsBytes(cf, 0x160u, kPatCoreHist2, sizeof(kPatCoreHist2))) {
                        out_wn.fn_get_last_core_act = cand;
                        break;
                    }
                }
            }
        }
    }

    if (rva_tbl36 != 0u && pe.IsRdataRva(rva_tbl36, 36u * 8u)) {
        const auto* tbl36 = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(rva_tbl36, 36u * 8u));
        if (tbl36 && tbl36[27] >= pe.ptr_base) {
            const uint32_t s27_rva = static_cast<uint32_t>(tbl36[27] - pe.ptr_base);
            if (pe.IsTextRva(s27_rva, 0x90u)) {
                const uint8_t* sp = pe.RvaToPtr(s27_rva, 0x90u);
                if (sp) {
                    for (size_t k = 0; k + 9u <= 0x90u; ++k) {
                        if (sp[k] == 0x49u && sp[k + 1u] == 0x8Du && sp[k + 2u] == 0x4Au &&
                            sp[k + 3u] == 0x40u && sp[k + 4u] == 0xE9u) {
                            int32_t jrel = 0;
                            std::memcpy(&jrel, sp + k + 5u, 4);
                            const uint32_t jtgt = static_cast<uint32_t>(
                                static_cast<int64_t>(s27_rva + k + 9u) + static_cast<int64_t>(jrel));
                            if (pe.IsTextRva(jtgt, 32u)) out_wn.fn_prov_calc_s27 = jtgt;
                            break;
                        }
                    }
                }
            }
        }
    }

    const uint32_t rva_cwm_slot = (SYM_kVHookCountryWriteMem_slot < sym_rvas.size()) ? sym_rvas[SYM_kVHookCountryWriteMem_slot] : 0u;
    if (rva_cwm_slot != 0u && pe.IsRdataRva(rva_cwm_slot + 0x20u, 8u)) {
        const auto* p20 = reinterpret_cast<const uint64_t*>(pe.RvaToPtr(rva_cwm_slot + 0x20u, 8u));
        if (p20 && *p20 >= pe.ptr_base) {
            const uint32_t vfn = static_cast<uint32_t>(*p20 - pe.ptr_base);
            uint32_t vb = 0, ve = 0;
            if (pe.LookupFunction(vfn, vb, ve) && ve > vb + 0x30u) {
                const uint8_t* vf = pe.RvaToPtr(vb, ve - vb);
                const size_t vsz = static_cast<size_t>(ve - vb);
                if (vf) {
                    for (size_t k = 0; k + 12u <= vsz; ++k) {
                        if (vf[k] == 0x48u && vf[k + 1u] == 0x8Du && vf[k + 2u] == 0x8Bu &&
                            vf[k + 3u] == 0x50u && vf[k + 4u] == 0x02u && vf[k + 5u] == 0x00u && vf[k + 6u] == 0x00u) {
                            for (size_t j = k + 7u; j + 5u <= k + 18u && j + 5u <= vsz; ++j) {
                                if (vf[j] == 0xE8u) {
                                    const uint32_t cand = read_rel32_call(vf, vb, j);
                                    if (cand && pe.IsTextRva(cand, 0x20u)) {
                                        const uint8_t* bp = pe.RvaToPtr(cand, 0x20u);
                                        if (bp && ContainsBytes(bp, 0x18u, reinterpret_cast<const uint8_t*>("\xFF\x41\x08"), 3u)) {
                                            out_wn.fn_border_stamp_rebuild = cand;
                                        }
                                    }
                                    break;
                                }
                            }
                            if (out_wn.fn_border_stamp_rebuild != 0u) break;
                        }
                    }
                }
            }
        }
    }
}

void ApplyWaveGHookSpec(const sig_engine::PeView& pe, uint32_t rva, eu4::HookSpec& dst) {
    dst.rva      = 0;
    dst.len      = 0;
    dst.near_len = 0;
    std::memset(dst.prologue, 0, sizeof(dst.prologue));
    if (rva == 0u || !pe.IsTextRva(rva, 16u)) return;
    const uint8_t* p = pe.RvaToPtr(rva, 16u);
    if (!p) return;
    const size_t avail = static_cast<size_t>(pe.size_of_image - rva);
    const size_t nlen  = sig_x64::AutoComputeNearLen(p, avail < 32u ? avail : 32u, 5u);
    if (nlen < 5u || nlen > 16u) return;
    dst.rva      = rva;
    dst.len      = 16u;
    dst.near_len = nlen;
    std::memcpy(dst.prologue, p, 16u);
}

struct LexerPunctTokens {
    uint32_t tok_gt = 0;
    uint32_t tok_lt = 0;
};

bool ExtractLexerPunctTokens(const sig_engine::PeView& pe,
                             uint32_t lexer_fn_rva,
                             LexerPunctTokens& out) noexcept {
    out = LexerPunctTokens{};
    if (lexer_fn_rva == 0u) return false;
    const uint32_t span = sig_engine::detail::ResolveFullFunctionSpan(pe, lexer_fn_rva, 0x2000u);
    if (span < 0x80u) return false;
    const uint32_t fn_beg = lexer_fn_rva;
    const uint32_t fn_end = fn_beg + span;
    const uint8_t* fn = pe.RvaToPtr(fn_beg, span);
    if (!fn) return false;

    auto is_0f_prefixed = [&](size_t base, const sig_x64::InsnInfo& ins) noexcept -> bool {
        return ins.opcode_off >= 1u && fn[base + ins.opcode_off - 1u] == 0x0Fu;
    };

    auto extract_case_tok = [&](uint32_t case_rva, uint32_t& tok_out) noexcept -> bool {
        if (case_rva < fn_beg || case_rva >= fn_end) return false;
        size_t p = static_cast<size_t>(case_rva - fn_beg);
        for (int step = 0; step < 8 && p < span; ++step) {
            const sig_x64::InsnInfo ins = sig_x64::DecodeInsn(fn + p, span - p);
            if (ins.len == 0 || p + ins.len > span) break;
            if (!is_0f_prefixed(p, ins) &&
                fn[p + ins.opcode_off] == 0xC7u &&
                ins.modrm_off != 0 &&
                ((fn[p + ins.modrm_off] >> 3) & 7u) == 0u &&
                !ins.has_rip_rel &&
                ins.disp_size > 0 && ins.disp32 == 0x14 &&
                ins.imm_size == 4) {
                uint32_t imm = 0;
                std::memcpy(&imm, fn + p + ins.imm_off, 4);
                tok_out = imm;
                return true;
            }
            if (ins.is_branch_or_call) break;
            p += ins.len;
        }
        return false;
    };

    size_t off = 0;
    while (off < span) {
        const sig_x64::InsnInfo ins = sig_x64::DecodeInsn(fn + off, span - off);
        if (ins.len == 0 || off + ins.len > span) break;
        const bool is_cmp_5c = (!is_0f_prefixed(off, ins) &&
                                fn[off + ins.opcode_off] == 0x83u &&
                                ins.modrm_off != 0 &&
                                (fn[off + ins.modrm_off] & 0xF8u) == 0xF8u &&
                                ins.imm_size == 1 &&
                                fn[off + ins.imm_off] == 0x5Cu);
        off += ins.len;
        if (!is_cmp_5c) continue;

        uint32_t idx_tbl_rva = 0;
        uint32_t jmp_tbl_rva = 0;
        bool has_ind_jmp = false;
        size_t scan = off;
        for (int k = 0; k < 10 && scan < span; ++k) {
            const sig_x64::InsnInfo si = sig_x64::DecodeInsn(fn + scan, span - scan);
            if (si.len == 0 || scan + si.len > span) break;
            if (idx_tbl_rva == 0u &&
                is_0f_prefixed(scan, si) &&
                fn[scan + si.opcode_off] == 0xB6u &&
                si.disp_size == 4 && si.disp32 > 0) {
                idx_tbl_rva = static_cast<uint32_t>(si.disp32);
            } else if (idx_tbl_rva != 0u && jmp_tbl_rva == 0u &&
                       !is_0f_prefixed(scan, si) &&
                       fn[scan + si.opcode_off] == 0x8Bu &&
                       si.disp_size == 4 && si.disp32 > 0) {
                jmp_tbl_rva = static_cast<uint32_t>(si.disp32);
            } else if (jmp_tbl_rva != 0u &&
                       !is_0f_prefixed(scan, si) &&
                       fn[scan + si.opcode_off] == 0xFFu &&
                       si.modrm_off != 0 &&
                       (fn[scan + si.modrm_off] & 0xF8u) == 0xE0u) {
                has_ind_jmp = true;
                break;
            }
            scan += si.len;
        }
        if (!has_ind_jmp || idx_tbl_rva == 0u || jmp_tbl_rva == 0u) continue;

        const uint8_t* idx_tbl = pe.RvaToPtr(idx_tbl_rva, 0x5Du);
        if (!idx_tbl) continue;
        uint8_t max_idx = 0;
        for (size_t i = 0; i < 0x5Du; ++i) {
            if (idx_tbl[i] > max_idx) max_idx = idx_tbl[i];
        }
        if (max_idx < 9u || max_idx > 32u) continue;

        const uint8_t* jmp_tbl = pe.RvaToPtr(jmp_tbl_rva, static_cast<size_t>(max_idx + 1u) * 4u);
        if (!jmp_tbl) continue;

        auto case_for_char = [&](uint8_t ch, uint32_t& tok_out) noexcept -> bool {
            const uint8_t slot = idx_tbl[ch - 0x21u];
            uint32_t case_rva = 0;
            std::memcpy(&case_rva, jmp_tbl + static_cast<size_t>(slot) * 4u, 4);
            return extract_case_tok(case_rva, tok_out);
        };

        uint32_t t_lb = 0, t_rb = 0, t_lp = 0, t_rp = 0, t_cm = 0;
        if (!case_for_char('{', t_lb) || t_lb != 3u ||
            !case_for_char('}', t_rb) || t_rb != 4u ||
            !case_for_char('(', t_lp) || t_lp != 5u ||
            !case_for_char(')', t_rp) || t_rp != 6u ||
            !case_for_char(',', t_cm) || t_cm != 8u) {
            continue;
        }

        uint32_t gt_tok = 0, lt_tok = 0;
        if (!case_for_char('>', gt_tok) || !case_for_char('<', lt_tok)) continue;
        if (gt_tok <= 0x0Fu || gt_tok >= 0x10000u ||
            lt_tok <= 0x0Fu || lt_tok >= 0x10000u ||
            gt_tok == lt_tok) {
            continue;
        }
        out.tok_gt = gt_tok;
        out.tok_lt = lt_tok;
        return true;
    }
    return false;
}

bool VerifyCacheAnchors(const sig_engine::PeView& pe, const std::vector<uint32_t>& sym_rvas) {
    const uint32_t s_rva = sym_rvas[SYM_RVA_Str_GovMechBg];
    const uint8_t* sp = (s_rva != 0) ? pe.RvaToPtr(s_rva, 20) : nullptr;
    if (!sp || std::memcmp(sp, "government_mechanics", 20) != 0) return false;

    const uint32_t iat_rva = sym_rvas[SYM_RVA_Iat_HeapAlloc];
    if (iat_rva == 0 || !pe.RvaToPtr(iat_rva, 8) ||
        iat_rva != pe.ResolveIatSlot("kernel32.dll", "HeapAlloc")) {
        return false;
    }

    const uint32_t du_rva = sym_rvas[SYM_kHookDailyUpdate];
    const uint8_t* dup = (du_rva != 0 && pe.IsTextRva(du_rva, 5)) ? pe.RvaToPtr(du_rva, 5) : nullptr;
    if (!dup) return false;
    const size_t avail = static_cast<size_t>(pe.size_of_image - du_rva);
    return sig_x64::AutoComputeNearLen(dup, avail < 32 ? avail : 32, 5) >= 5;
}

void AppendOverrideItem(SigResolveReport& out, size_t& pos, const char* item) noexcept {
    sig_engine::AppendSleptContractName(out.override_summary, sizeof(out.override_summary), pos, item);
}

void LoadEu4OverrideTable(const sig_engine::PeView& pe,
                          const wchar_t* cache_dir,
                          bool is_live_relocated,
                          const char* override_json_text,
                          size_t override_json_len,
                          sig_engine::OverrideTable& out_ov) {
    out_ov = sig_engine::OverrideTable{};
    if (override_json_text != nullptr && override_json_len > 0u) {
        sig_engine::PeFingerprint fp{};
        if (sig_engine::ComputePeFingerprint(pe, fp, false, nullptr)) {
            (void)out_ov.ParseFromString(override_json_text, override_json_len, fp, &pe);
        }
        return;
    }
    wchar_t exe_path[MAX_PATH]{};
    const wchar_t* opt_exe = nullptr;
    if (is_live_relocated && GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0u) {
        opt_exe = exe_path;
    }
    (void)sig_engine::LoadOverrideTableFromSearchDirs(
        pe, L"eu4_overrides.json", cache_dir,
        is_live_relocated ? reinterpret_cast<const void*>(&ResolveAllEu4Symbols) : nullptr,
        true, out_ov, opt_exe);
}

void ApplyPreTableOverrides(const sig_engine::PeView& pe,
                            const sig_engine::OverrideTable& ov,
                            std::vector<uint32_t>& sym_rvas,
                            std::vector<uint32_t>& off_vals,
                            SigResolveReport& out,
                            size_t& ov_pos) {
    if (!ov.matched_pe) return;
    if (!ov.sym_overrides.empty()) {
        for (uint32_t i = 0; i < kSymCount; ++i) {
            const char* nm = kSymNames[i];
            if (!nm) continue;
            const bool is_global_sym = (std::strncmp(nm, "RVA_", 4u) == 0 ||
                                        std::strncmp(nm, "kCompoundEff", 12u) == 0);
            if (!is_global_sym) continue;
            uint32_t rva = 0u;
            if (ov.LookupSym(nm, rva) && (rva == 0u || rva < pe.size_of_image)) {
                sym_rvas[i] = rva;
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, nm);
            }
        }
    }
    if (!ov.off_overrides.empty()) {
        for (uint32_t i = 0; i < kOffCount; ++i) {
            const char* nm = kOffNames[i];
            if (!nm) continue;
            uint32_t val = 0u;
            if (ov.LookupOff(nm, val) && val <= 0x100000u) {
                off_vals[i] = val;
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, nm);
            }
        }
    }
}

void ApplyPostContractOverrides(const sig_engine::PeView& pe,
                                const sig_engine::OverrideTable& ov,
                                SigResolveReport& out,
                                size_t& ov_pos) {
    if (!ov.matched_pe) return;

    auto apply_hook_override = [&](const char* disp_name, const char* spec_name, eu4::HookSpec& hs) {
        if (ov.sym_overrides.empty()) return;
        uint32_t rva = 0u;
        const char* matched = nullptr;
        if (disp_name && ov.LookupSym(disp_name, rva)) {
            matched = disp_name;
        } else if (spec_name && ov.LookupSym(spec_name, rva)) {
            matched = spec_name;
        }
        if (!matched) return;
        if (rva == 0u) {
            SleepHookSpec(hs);
            ++out.overrides_applied;
            AppendOverrideItem(out, ov_pos, matched);
            return;
        }
        if (!pe.IsTextRva(rva, 5u)) return;
        const uint8_t* code = pe.RvaToPtr(rva, 24u);
        if (!code) code = pe.RvaToPtr(rva, 5u);
        if (!code) return;
        const size_t avail = static_cast<size_t>(pe.size_of_image - rva);
        const size_t nl = sig_x64::AutoComputeNearLen(code, avail < 32u ? avail : 32u, 5u);
        if (nl < 5u || nl > 24u || nl > avail) return;
        const size_t vlen = (avail < 16u) ? nl : ((nl > 16u) ? nl : 16u);
        hs.rva      = rva;
        hs.near_len = nl;
        hs.len      = (vlen <= 24u) ? vlen : nl;
        std::memset(hs.prologue, 0, sizeof(hs.prologue));
        std::memcpy(hs.prologue, code, hs.len);
        ++out.overrides_applied;
        AppendOverrideItem(out, ov_pos, matched);
    };
#define EU4_OV_HOOK(nm, hs, dh1, dh2, bh1, bh2) \
    apply_hook_override(nm, #hs, eu4::hs);
    EU4_BODY_CONTRACT_SLOTS(EU4_OV_HOOK)
#undef EU4_OV_HOOK

    auto apply_vhook_override = [&](const char* disp_name, const char* spec_name, eu4::VTableHookSpec& vhs) {
        if (ov.sym_overrides.empty()) return;
        uint32_t rva = 0u;
        const char* matched = nullptr;
        if (disp_name && ov.LookupSym(disp_name, rva)) {
            matched = disp_name;
        } else if (spec_name && ov.LookupSym(spec_name, rva)) {
            matched = spec_name;
        }
        if (matched) {
            if (rva == 0u) {
                SleepVTableHookSpec(vhs);
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, matched);
            } else if (pe.IsRdataRva(rva, 8u)) {
                uint32_t fn = 0u;
                if (pe.ReadPtrRva(rva, fn) && pe.IsTextRva(fn, 5u)) {
                    vhs.slot_rva = rva;
                    vhs.fn_rva   = fn;
                    ++out.overrides_applied;
                    AppendOverrideItem(out, ov_pos, matched);
                }
            } else if (pe.IsTextRva(rva, 5u)) {
                vhs.fn_rva = rva;
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, matched);
            }
        }

        auto check_sub = [&](const char* base_nm, bool is_slot) {
            if (!base_nm) return;
            char key[96]{};
            _snprintf_s(key, sizeof(key), _TRUNCATE, "%s_%s", base_nm, is_slot ? "slot" : "fn");
            uint32_t sub_rva = 0u;
            if (!ov.LookupSym(key, sub_rva)) return;
            if (sub_rva == 0u) {
                SleepVTableHookSpec(vhs);
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, key);
            } else if (is_slot && pe.IsRdataRva(sub_rva, 8u)) {
                vhs.slot_rva = sub_rva;
                if (vhs.fn_rva == 0u) {
                    uint32_t fn = 0u;
                    if (pe.ReadPtrRva(sub_rva, fn) && pe.IsTextRva(fn, 5u)) vhs.fn_rva = fn;
                }
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, key);
            } else if (!is_slot && pe.IsTextRva(sub_rva, 5u)) {
                vhs.fn_rva = sub_rva;
                ++out.overrides_applied;
                AppendOverrideItem(out, ov_pos, key);
            }
        };
        check_sub(disp_name, true);
        check_sub(spec_name, true);
        check_sub(disp_name, false);
        check_sub(spec_name, false);
    };
#define EU4_OV_VHOOK(nm, vhs, dh1, dh2, bh1, bh2) \
    apply_vhook_override(nm, #vhs, eu4::vhs);
    EU4_VTABLE_BODY_CONTRACT_SLOTS(EU4_OV_VHOOK)
#undef EU4_OV_VHOOK

    auto apply_extra_global = [&](const char* nm, uintptr_t& dst) {
        if (ov.sym_overrides.empty()) return;
        uint32_t rva = 0u;
        if (ov.LookupSym(nm, rva) && (rva == 0u || rva < pe.size_of_image)) {
            dst = rva;
            ++out.overrides_applied;
            AppendOverrideItem(out, ov_pos, nm);
        }
    };
    apply_extra_global("RVA_Fn_TrigGovAttrBool", eu4::RVA_Fn_TrigGovAttrBool);
    apply_extra_global("RVA_Vtbl_TrigGovAttrBool", eu4::RVA_Vtbl_TrigGovAttrBool);
    apply_extra_global("RVA_Fn_AiFmIsOngoing", eu4::RVA_Fn_AiFmIsOngoing);
    apply_extra_global("RVA_g_AiFmMinActScore", eu4::RVA_g_AiFmMinActScore);
    apply_extra_global("RVA_Vtbl_TrigAbsolutism", eu4::RVA_Vtbl_TrigAbsolutism);
    apply_extra_global("RVA_Vtbl_TrigLightShip", eu4::RVA_Vtbl_TrigLightShip);
    apply_extra_global("RVA_Vtbl_TrigHeavyShip", eu4::RVA_Vtbl_TrigHeavyShip);
    apply_extra_global("RVA_Vtbl_SetCtryFlagEff", eu4::RVA_Vtbl_SetCtryFlagEff);
    apply_extra_global("RVA_Vtbl_ClrCtryFlagEff", eu4::RVA_Vtbl_ClrCtryFlagEff);
    apply_extra_global("RVA_Vtbl_TrigFormerColonial", eu4::RVA_Vtbl_TrigFormerColonial);
    apply_extra_global("RVA_Vtbl_TrigIsIsland", eu4::RVA_Vtbl_TrigIsIsland);
    apply_extra_global("RVA_Vtbl_TrigNumOfLoans", eu4::RVA_Vtbl_TrigNumOfLoans);
    apply_extra_global("RVA_Vtbl_TrigGovRank", eu4::RVA_Vtbl_TrigGovRank);
    apply_extra_global("RVA_Vtbl_TrigNormalHist", eu4::RVA_Vtbl_TrigNormalHist);
    apply_extra_global("RVA_Vtbl_TrigIsReligEnabled", eu4::RVA_Vtbl_TrigIsReligEnabled);
    apply_extra_global("RVA_Vtbl_TrigUsesDoom", eu4::RVA_Vtbl_TrigUsesDoom);
    apply_extra_global("RVA_Fn_CtryUsesDoom", eu4::RVA_Fn_CtryUsesDoom);
    apply_extra_global("RVA_g_EstateDb", eu4::RVA_g_EstateDb);
    apply_extra_global("RVA_Vtbl_TrigSameTradeNode", eu4::RVA_Vtbl_TrigSameTradeNode);
    apply_extra_global("RVA_Vtbl_TrigHasOwnerAccCult", eu4::RVA_Vtbl_TrigHasOwnerAccCult);
    apply_extra_global("RVA_Vtbl_TrigIsPartOfHRE", eu4::RVA_Vtbl_TrigIsPartOfHRE);
    apply_extra_global("RVA_Vtbl_TrigOwnerCulture", eu4::RVA_Vtbl_TrigOwnerCulture);
    apply_extra_global("RVA_Vtbl_TrigProvGroup", eu4::RVA_Vtbl_TrigProvGroup);
    apply_extra_global("RVA_Vtbl_TrigIsRevolutionary", eu4::RVA_Vtbl_TrigIsRevolutionary);
    apply_extra_global("RVA_Fn_PowerUpkeepBase", eu4::RVA_Fn_PowerUpkeepBase);
    apply_extra_global("RVA_Fn_GetMaxFreeDipLeaders", eu4::RVA_Fn_GetMaxFreeDipLeaders);
    apply_extra_global("RVA_Fn_CModHasMod", eu4::RVA_Fn_CModHasMod);
    apply_extra_global("RVA_g_LeaderUpkeepCost", eu4::RVA_g_LeaderUpkeepCost);
    apply_extra_global("RVA_Fn_UpdTotDev_Check", eu4::RVA_Fn_UpdTotDev_Check);
    apply_extra_global("RVA_Fn_CalcTotalDev", eu4::RVA_Fn_CalcTotalDev);
    apply_extra_global("RVA_g_DevCapVal", eu4::RVA_g_DevCapVal);
    apply_extra_global("RVA_Fn_UpdTotDev_E2C", eu4::RVA_Fn_UpdTotDev_E2C);
    apply_extra_global("RVA_Fn_UpdTotDev_E34", eu4::RVA_Fn_UpdTotDev_E34);
    apply_extra_global("RVA_g_E34Min", eu4::RVA_g_E34Min);
    apply_extra_global("RVA_g_E34Max", eu4::RVA_g_E34Max);
    apply_extra_global("RVA_g_ModDefTable", eu4::RVA_g_ModDefTable);
    apply_extra_global("RVA_Vtbl_TrigNonSovSubjHolds", eu4::RVA_Vtbl_TrigNonSovSubjHolds);
    apply_extra_global("RVA_Fn_DateGetDayOfYear", eu4::RVA_Fn_DateGetDayOfYear);
    apply_extra_global("RVA_Vtbl_TrigIsHomeOwnerArea", eu4::RVA_Vtbl_TrigIsHomeOwnerArea);
    apply_extra_global("RVA_Vtbl_TrigIsCore", eu4::RVA_Vtbl_TrigIsCore);
    apply_extra_global("RVA_Vtbl_TrigDevelopment", eu4::RVA_Vtbl_TrigDevelopment);
    apply_extra_global("RVA_Vtbl_TrigHasOpinion", eu4::RVA_Vtbl_TrigHasOpinion);
    apply_extra_global("RVA_Fn_TokenToStr", eu4::RVA_Fn_TokenToStr);
    apply_extra_global("RVA_Fn_CoalitionFallback", eu4::RVA_Fn_CoalitionFallback);
    apply_extra_global("RVA_Fn_CoalitionPushPtr", eu4::RVA_Fn_CoalitionPushPtr);
    apply_extra_global("RVA_Fn_CountsTowardsRelLimit", eu4::RVA_Fn_CountsTowardsRelLimit);
    apply_extra_global("RVA_Fn_CListPushTag", eu4::RVA_Fn_CListPushTag);
    apply_extra_global("RVA_Fn_S33_A07320", eu4::RVA_Fn_S33_A07320);
    apply_extra_global("RVA_CtryDailyUpd_FlushSite", eu4::RVA_CtryDailyUpd_FlushSite);
    apply_extra_global("RVA_CtryDailyUpd_FlushRes", eu4::RVA_CtryDailyUpd_FlushRes);
    apply_extra_global("RVA_CtryDailyUpd_ReasonStr", eu4::RVA_CtryDailyUpd_ReasonStr);
    apply_extra_global("RVA_Fn_CtryCachedDataUpd", eu4::RVA_Fn_CtryCachedDataUpd);
    apply_extra_global("RVA_RK_BorderDivStart", eu4::RVA_RK_BorderDivStart);
    apply_extra_global("RVA_RK_BorderDivExit", eu4::RVA_RK_BorderDivExit);
    apply_extra_global("RVA_RK_Zero1C38Start", eu4::RVA_RK_Zero1C38Start);
    apply_extra_global("RVA_RK_Zero1C38Exit", eu4::RVA_RK_Zero1C38Exit);
    apply_extra_global("RVA_RK_Zero2060Start", eu4::RVA_RK_Zero2060Start);
    apply_extra_global("RVA_RK_Zero2060Exit", eu4::RVA_RK_Zero2060Exit);
    apply_extra_global("RVA_Fn_EffResolveEventTgt", eu4::RVA_Fn_EffResolveEventTgt);
    apply_extra_global("RVA_g_EventTgtNames", eu4::RVA_g_EventTgtNames);
    apply_extra_global("RVA_g_EventTgtEmptyStr", eu4::RVA_g_EventTgtEmptyStr);
    apply_extra_global("RVA_Vtbl_SaveEventTgtEff", eu4::RVA_Vtbl_SaveEventTgtEff);
    apply_extra_global("RVA_Fn_SaveEventTgtScope", eu4::RVA_Fn_SaveEventTgtScope);
    apply_extra_global("RVA_Vtbl_RemBuildingEff", eu4::RVA_Vtbl_RemBuildingEff);
    apply_extra_global("RVA_Fn_TrigIsPartOfHRE", eu4::RVA_Fn_TrigIsPartOfHRE);
    apply_extra_global("RVA_Fn_TrigCulture", eu4::RVA_Fn_TrigCulture);
    apply_extra_global("RVA_Str_EvOptRKReason", eu4::RVA_Str_EvOptRKReason);
    apply_extra_global("RVA_Fn_ResolveEventHandle", eu4::RVA_Fn_ResolveEventHandle);
    apply_extra_global("RVA_Vtbl_TrigIsNeighborOf", eu4::RVA_Vtbl_TrigIsNeighborOf);
    apply_extra_global("RVA_Vtbl_TrigDynasty", eu4::RVA_Vtbl_TrigDynasty);
    apply_extra_global("RVA_Fn_RulerHasDynasty", eu4::RVA_Fn_RulerHasDynasty);
    apply_extra_global("RVA_Fn_GetDatabase1F9210", eu4::RVA_Fn_GetDatabase1F9210);
    apply_extra_global("RVA_Fn_VecPushTagDFDE0", eu4::RVA_Fn_VecPushTagDFDE0);
    apply_extra_global("RVA_Fn_CalcTotalUnrest", eu4::RVA_Fn_CalcTotalUnrest);
    apply_extra_global("RVA_Fn_RebelAddA85650", eu4::RVA_Fn_RebelAddA85650);
    apply_extra_global("RVA_g_AeCacheEts", eu4::RVA_g_AeCacheEts);

    auto apply_extra_off = [&](const char* nm, uint32_t& dst) {
        if (ov.off_overrides.empty()) return;
        uint32_t val = 0u;
        if (ov.LookupOff(nm, val) && val <= 0x100000u) {
            dst = val;
            ++out.overrides_applied;
            AppendOverrideItem(out, ov_pos, nm);
        }
    };
    apply_extra_off("OFF_Ctry_RKDirty", eu4::OFF_Ctry_RKDirty);
    apply_extra_off("OFF_Ctry_RKReason", eu4::OFF_Ctry_RKReason);
    apply_extra_off("OFF_Ctry_CachedData", eu4::OFF_Ctry_CachedData);
    apply_extra_off("OFF_StaticMods_ArmyTrad", eu4::OFF_StaticMods_ArmyTrad);
    apply_extra_off("OFF_StaticMods_NavyTrad", eu4::OFF_StaticMods_NavyTrad);
    apply_extra_off("TOK_LexerGt", eu4::TOK_LexerGt);
    apply_extra_off("TOK_LexerLt", eu4::TOK_LexerLt);

    out.force_disabled_count = static_cast<uint32_t>(ov.force_disable_subsystems.size());
}

void SyncPostContractHooksToSymRvas(std::vector<uint32_t>& dst) noexcept {
    auto sync_hook = [&](uint16_t id, const eu4::HookSpec& hs) noexcept {
        if (id < dst.size()) {
            dst[id] = (hs.rva != 0u && hs.near_len >= 5u) ? static_cast<uint32_t>(hs.rva) : 0u;
        }
    };
    auto sync_vhook = [&](uint16_t slot_id, uint16_t fn_id, const eu4::VTableHookSpec& vhs) noexcept {
        if (slot_id < dst.size()) dst[slot_id] = static_cast<uint32_t>(vhs.slot_rva);
        if (fn_id < dst.size())   dst[fn_id]   = static_cast<uint32_t>(vhs.fn_rva);
    };
    if (SYM_RVA_Vtbl_TrigProvGroup < dst.size()) dst[SYM_RVA_Vtbl_TrigProvGroup] = static_cast<uint32_t>(eu4::RVA_Vtbl_TrigProvGroup);
    if (SYM_RVA_g_ModDefTable < dst.size())      dst[SYM_RVA_g_ModDefTable]      = static_cast<uint32_t>(eu4::RVA_g_ModDefTable);
#define EU4_SYNC_H(x) sync_hook(SYM_##x, eu4::x)
#define EU4_SYNC_V(x) sync_vhook(SYM_##x##_slot, SYM_##x##_fn, eu4::x)
    EU4_SYNC_H(kHookReadFixedPoint);
    EU4_SYNC_H(kHookPhysfsPlatformStat);
    EU4_SYNC_H(kHookPhysfsPlatformOpenRead);
    EU4_SYNC_H(kHookPhysfsPlatformDelete);
    EU4_SYNC_H(kHookCalcChecksumHashFile);
    EU4_SYNC_H(kHookZipDeflateStream);
    EU4_SYNC_H(kHookZipExtractFile);
    EU4_SYNC_H(kHookAppUpdateOneFrame);
    EU4_SYNC_H(kHookYieldToRender);
    EU4_SYNC_H(kHookInGameRender);
    EU4_SYNC_H(kHookGetRelativeStrength);
    EU4_SYNC_H(kHookProvGetTax);
    EU4_SYNC_H(kHookProvGetProd);
    EU4_SYNC_H(kHookProvGetManp);
    EU4_SYNC_H(kHookProvCalcModInvalid);
    EU4_SYNC_H(kProbeHasMilAccess);
    EU4_SYNC_H(kProbeGetFortLevel);
    EU4_SYNC_H(kProbeUpdateBorderDist);
    EU4_SYNC_H(kProbeProvGetDev);
    EU4_SYNC_H(kProbeProvGetUnrest);
    EU4_SYNC_H(kProbeOutlinerUpdate);
    EU4_SYNC_H(kHookDiploSetRelEntry);
    EU4_SYNC_H(kHookDiploClear);
    EU4_SYNC_H(kHookCtryRebuildAtWar);
    EU4_SYNC_H(kHookCtryUpdateWarLists);
    EU4_SYNC_H(kHookCtrySetOverlord);
    EU4_SYNC_H(kHookCtryInit);
    EU4_SYNC_H(kHookCtryMonthlySerial);
    EU4_SYNC_H(kHookGSInitSavegame);
    EU4_SYNC_H(kHookProvSetFortMaint);
    EU4_SYNC_H(kHookGovMechUiGuard);
    EU4_SYNC_H(kHookClimateWinter);
    EU4_SYNC_H(kHookProvPruneMods);
    EU4_SYNC_H(kProbeCtryUpdEstates);
    EU4_SYNC_H(kProbeCtryTrdRouteClr);
    EU4_SYNC_H(kProbeMonthRebelFac);
    EU4_SYNC_H(kProbeAiForeignMin);
    EU4_SYNC_H(kHookMetaCond);
    EU4_SYNC_H(kHookMetaParam);
    EU4_SYNC_H(kHookEventCanTrigger);
    EU4_SYNC_H(kHookRefreshKnowledge);
    EU4_SYNC_H(kHookUpdateTruce);
    EU4_SYNC_H(kHookRelCheckA758C0);
    EU4_SYNC_H(kHookRelUndA6BCF0);
    EU4_SYNC_H(kHookCtryCheck35A470);
    EU4_SYNC_H(kHookEstateUpdatePriv);
    EU4_SYNC_H(kHookAiCalcProvVal);
    EU4_SYNC_H(kHookProvSetOwner);
    EU4_SYNC_H(kHookProvSetOwner2);
    EU4_SYNC_H(kHookProvSetOwner3);
    EU4_SYNC_H(kHookProvSetReligion);
    EU4_SYNC_H(kHookProvAddCore);
    EU4_SYNC_H(kHookProvRemCore);
    EU4_SYNC_H(kHookProvXferClaim);
    EU4_SYNC_H(kHookProvAddClaim);
    EU4_SYNC_H(kHookProvRemClaim);
    EU4_SYNC_H(kHookDailyUpdate);
    EU4_SYNC_H(kHookDailySub);
    EU4_SYNC_H(kHookMonthlySub);
    EU4_SYNC_H(kHookGetFromScope);
    EU4_SYNC_H(kHookGetVariable);
    EU4_SYNC_H(kHookSetVariable);
    EU4_SYNC_H(kHookHasVariable);
    EU4_SYNC_H(kHookProvReset);
    EU4_SYNC_H(kHookCountryReset);
    EU4_SYNC_H(kHookMapClear);
    EU4_SYNC_H(kHookNativeMut1);
    EU4_SYNC_H(kHookNativeMut2);
    EU4_SYNC_H(kHookNativeMut3);
    EU4_SYNC_H(kHookNativeMut4);
    EU4_SYNC_H(kHookChangeTags);
    EU4_SYNC_H(kHookAndTrig);
    EU4_SYNC_H(kHookFlagsSet);
    EU4_SYNC_H(kHookFlagsClear);
    EU4_SYNC_H(kHookFlagsClearAll);
    EU4_SYNC_H(kHookCountryCalcMod);
    EU4_SYNC_H(kHookRecalcEstate);
    EU4_SYNC_H(kHookEstateIsValid);
    EU4_SYNC_H(kHookGovReformIsPotential);
    EU4_SYNC_H(kHookGovReformIsValid);
    EU4_SYNC_H(kHookCopyStaticModAssign);
    EU4_SYNC_H(kHookValidateReforms);
    EU4_SYNC_H(kHookDiploActionCond);
    EU4_SYNC_H(kHookNewDiploVisible);
    EU4_SYNC_H(kHookNewDiploAllowed);
    EU4_SYNC_H(kHookNewDiploAIWill);
    EU4_SYNC_H(kHookMonProg3E0C30);
    EU4_SYNC_H(kHookCtryMod34D160);
    EU4_SYNC_H(kHookCtryMod34DEA0);
    EU4_SYNC_H(kHookCtryMod2E1670);
    EU4_SYNC_H(kHookMercCanHire);
    EU4_SYNC_H(kHookAddAvailMercs);
    EU4_SYNC_H(kHookUpdateTriggeredMods);
    EU4_SYNC_H(kHookCTrigModEval);
    EU4_SYNC_H(kHookGetLoyaltyEquil);
    EU4_SYNC_H(kHookDiploAddActive);
    EU4_SYNC_H(kHookInGameIdle);
    EU4_SYNC_H(kHookAlertMgrUpdate);
    EU4_SYNC_H(kHookTopBarUpdate);
    EU4_SYNC_H(kHookHREStripUpdate);
    EU4_SYNC_H(kHookUpdateSession);
    EU4_SYNC_H(kHookDailyTbb1);
    EU4_SYNC_H(kHookDailyProvTbb2);
    EU4_SYNC_H(kHookProvCalcS12);
    EU4_SYNC_H(kHookProvCalcS15);
    EU4_SYNC_H(kHookProvCalcS21);
    EU4_SYNC_H(kHookProvCalcS22);
    EU4_SYNC_H(kHookProvUpdTradePow);
    EU4_SYNC_H(kHookDailyProvTbb1);
    EU4_SYNC_H(kHookThreadPoolInit);
    EU4_SYNC_H(kHookThreadPoolWorker);
    EU4_SYNC_H(kHookParallelFor);
    EU4_SYNC_H(kHookParallelWait2);
    EU4_SYNC_H(kHookLargeFileDtor);
    EU4_SYNC_H(kHookLargeFileStart);
    EU4_SYNC_H(kHookLargeFileAccept);
    EU4_SYNC_H(kHookLargeFileSendNext);
    EU4_SYNC_H(kHookLargeFileUpdate);
    EU4_SYNC_H(kHookNakamaSend);
    EU4_SYNC_H(kHookReaderReadBlob);
    EU4_SYNC_H(kHookWriterWriteBlob);
    EU4_SYNC_H(kHookBookmarkDiploExec);
    EU4_SYNC_H(kHookCModAdd);
    EU4_SYNC_H(kHookCModGetVal);
    EU4_SYNC_H(kHookMt19937Next);
    EU4_SYNC_H(kHookIsTradeNodeDownstream);
    EU4_SYNC_H(kHookCtryRemoveTimedMods);
    EU4_SYNC_H(kHookUpdateTrust);
    EU4_SYNC_H(kHookOpinionProvOwn);
    EU4_SYNC_H(kHookOpinionProvSubj);
    EU4_SYNC_H(kHookGetToleranceOfReligion);
    EU4_SYNC_H(kHookGovHasReformAttr);
    EU4_SYNC_H(kHookFindStaticModifier);
    EU4_SYNC_H(kHookSuperRegionTrig);
    EU4_SYNC_H(kHookIsInSameFederation);
    EU4_SYNC_H(kHookAreaTrig);
    EU4_SYNC_H(kHookRegionTrig);
    EU4_SYNC_H(kHookProvGroupTrig);
    EU4_SYNC_H(kHookCalcBaseWarScore);
    EU4_SYNC_H(kHookIsWithinAdjDepth);
    EU4_SYNC_H(kHookCalcAiProvWeight);
    EU4_SYNC_H(kHookIsProvInRange);
    EU4_SYNC_H(kHookUpdatePortTable);
    EU4_SYNC_H(kHookAiArmySearch);
    EU4_SYNC_H(kHookUnitPathSearch);
    EU4_SYNC_H(kHookUnitNeighbourMoves);
    EU4_SYNC_H(kHookArmyHasMod);
    EU4_SYNC_H(kHookArmyGetModVal);
    EU4_SYNC_H(kHookRoughTravel);
    EU4_SYNC_H(kHookEtsTableLookup);
    EU4_SYNC_H(kHookCtryGetCachedMods);
    EU4_SYNC_H(kHookProvAddTempMod);
    EU4_SYNC_H(kHookProvReadMember);
    EU4_SYNC_H(kHookChecksumTaskInvoke);
    EU4_SYNC_H(kHookDatabaseLoad);
    EU4_SYNC_H(kHookMenuChecksumPoll);
    EU4_SYNC_V(kVHookSetVarEff);
    EU4_SYNC_V(kVHookChangeVarEff);
    EU4_SYNC_V(kVHookSubVarEff);
    EU4_SYNC_V(kVHookMulVarEff);
    EU4_SYNC_V(kVHookDivVarEff);
    EU4_SYNC_V(kVHookRoundVarEff);
    EU4_SYNC_V(kVHookSqrtVarEff);
    EU4_SYNC_V(kVHookModVarEff);
    EU4_SYNC_V(kVHookCheckVarTrig);
    EU4_SYNC_V(kVHookIsEqVarTrig);
    EU4_SYNC_V(kVHookVarArithTrig);
    EU4_SYNC_V(kVHookWriteMembers);
    EU4_SYNC_V(kVHookReadMember);
    EU4_SYNC_V(kVHookProvWriteMem);
    EU4_SYNC_V(kVHookCountryWriteMem);
    EU4_SYNC_V(kVHookOrTrig);
    EU4_SYNC_V(kVHookNotTrig);
    EU4_SYNC_V(kVHookIfEff);
    EU4_SYNC_V(kVHookEveryProvEff);
    EU4_SYNC_V(kVHookEveryOwnedEff);
    EU4_SYNC_V(kVHookProvGroupEff);
    EU4_SYNC_V(kVHookProvGroup2Eff);
    EU4_SYNC_V(kVHookRegionEff);
    EU4_SYNC_V(kVHookProvList6783E0);
    EU4_SYNC_V(kVHookWhileEff);
    EU4_SYNC_V(kVHookAddProvModEff);
    EU4_SYNC_V(kVHookRemProvModEff);
    EU4_SYNC_V(kVHookAddCtryModEff);
    EU4_SYNC_V(kVHookRemCtryModEff);
    EU4_SYNC_V(kVHookHasProvModTrig);
    EU4_SYNC_V(kVHookHasCtryModTrig);
    EU4_SYNC_V(kVHookAnyProvTrig);
    EU4_SYNC_V(kVHookHasProvFlag);
    EU4_SYNC_V(kVHookHasCountryFlag);
    EU4_SYNC_V(kVHookFlagsReadMember);
    EU4_SYNC_V(kVHookExportVarEff);
    EU4_SYNC_V(kVHookLocResolve);
    EU4_SYNC_V(kVHookAndBoolWrap);
    EU4_SYNC_V(kVHookScopeSwitchTrig);
    EU4_SYNC_V(kVHookScopeSwitchEff);
    EU4_SYNC_V(kVHookTriggerSwitchEff);
    EU4_SYNC_V(kVHookTextLexerGnt);
    EU4_SYNC_V(kVHookAnyCountryTrig);
    EU4_SYNC_V(kVHookAnyKnownCountryTrig);
    EU4_SYNC_V(kVHookChangeBaseDevEff);
    EU4_SYNC_V(kVHookEveryCountryEff);
    EU4_SYNC_V(kVHookAllProvCount);
#undef EU4_SYNC_H
#undef EU4_SYNC_V
}

bool RunResolveInternal(uintptr_t module_base,
                        const wchar_t* cache_dir,
                        SigResolveReport& out,
                        bool is_live_relocated,
                        const char* const* fail_sym_names,
                        size_t fail_sym_count,
                        uint8_t body_contract_mode,
                        const char* override_json_text = nullptr,
                        size_t override_json_len = 0u,
                        bool allow_parallel_live = false) {
    out = SigResolveReport{};
    out.total_symbols = kSymCount;
    out.total_offsets = kOffCount;

    LARGE_INTEGER freq{}, t_start{}, t_cur{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t_start);

    sig_engine::PeView pe{};
    if (!pe.InitFromMappedImage(module_base, is_live_relocated)) {
        _snprintf_s(out.summary, sizeof(out.summary), _TRUNCATE, "Invalid PE64 image at 0x%llX",
                    static_cast<unsigned long long>(module_base));
        return false;
    }
    if (is_live_relocated && allow_parallel_live) {
        pe.allow_parallel = true;
    }
    out.valid_pe = true;
    out.pe_timestamp = pe.timestamp;
    out.pe_size_of_image = pe.size_of_image;

    sig_engine::OverrideTable override_table{};
    LoadEu4OverrideTable(pe, cache_dir, is_live_relocated, override_json_text, override_json_len, override_table);
    g_active_overrides = override_table;

    std::vector<uint32_t> sym_rvas(kSymCount, 0);
    std::vector<uint32_t> off_vals(kOffCount, 0);
    uint8_t extra_blob[kExtraBlobSize] = {};

    uint64_t cache_sig_hash = kSigTableHash ^ ComputeContractTableHash();
    if (override_table.matched_pe) {
        cache_sig_hash ^= (override_table.override_hash * 0x9E3779B97F4A7C15ULL);
    }
    const sig_engine::DiskCacheConfig cache_cfg{ cache_dir, L"eu4_sigs", 0x43533445u , 16u };
    const bool use_cache = (cache_dir != nullptr && cache_dir[0] != L'\0' && fail_sym_count == 0 && body_contract_mode != 0u);
    if (use_cache &&
        sig_engine::RvaDiskCache::Load(
            cache_cfg, pe.timestamp, pe.size_of_image, pe.checksum, cache_sig_hash,
            kSymCount, kOffCount, sizeof(extra_blob), sym_rvas, off_vals, extra_blob) &&
        extra_blob[kExtraBaseBytes] == body_contract_mode &&
        VerifyCacheAnchors(pe, sym_rvas)) {
        out.from_cache = true;
    } else {
        std::memset(extra_blob, 0, sizeof(extra_blob));

        static_assert(sizeof(IatDesc)       == sizeof(ckit::sig::IatDesc));
        static_assert(sizeof(StrDesc)       == sizeof(ckit::sig::StrDesc));
        static_assert(sizeof(CtfiKwDesc)    == sizeof(ckit::sig::CtfiKwDesc));
        static_assert(sizeof(CtfiSymDesc)   == sizeof(ckit::sig::CtfiSymDesc));
        static_assert(sizeof(AobDesc)       == sizeof(ckit::sig::AobDesc));
        static_assert(sizeof(FallbackDesc)  == sizeof(ckit::sig::FallbackDesc));
        static_assert(sizeof(CallGraphDesc) == sizeof(ckit::sig::CallGraphDesc));
        static_assert(sizeof(RipRelDesc)    == sizeof(ckit::sig::RipRelDesc));
        static_assert(sizeof(MidSiteDesc)   == sizeof(ckit::sig::MidSiteDesc));
        static_assert(sizeof(StructOffDesc) == sizeof(ckit::sig::StructOffDesc));
        static_assert(sizeof(TblBindDesc)   == sizeof(ckit::sig::TblBindDesc));
        static_assert(sizeof(FnSymBind)     == sizeof(ckit::sig::FnSymBind));
        static_assert(sizeof(VtblDerefDesc) == sizeof(ckit::sig::VtblDerefDesc));
        static_assert(sizeof(RevPtrDesc)    == sizeof(ckit::sig::RevPtrDesc));

        const ckit::sig::TableExpandSpec tbl_expands[2] = {
            { SYM_RVA_CalcMod_SlotTable120, reinterpret_cast<const ckit::sig::TblBindDesc*>(kCalcMod120Binds), std::size(kCalcMod120Binds) },
            { SYM_RVA_Tbl_ProvCalc36,       reinterpret_cast<const ckit::sig::TblBindDesc*>(kProvCalc36Binds), std::size(kProvCalc36Binds) },
        };
        static constexpr uint16_t kCompSlotSyms[8] = {
            SYM_kCompoundEffSlots_0_, SYM_kCompoundEffSlots_1_,
            SYM_kCompoundEffSlots_2_, SYM_kCompoundEffSlots_3_,
            SYM_kCompoundEffSlots_4_, SYM_kCompoundEffSlots_5_,
            SYM_kCompoundEffSlots_6_, SYM_kCompoundEffSlots_7_,
        };
        const ckit::sig::MultiRevSlotSpec multi_rev[1] = {
            { SYM_kCompoundEffFnRva, kCompSlotSyms, 8 },
        };

        ckit::sig::SigTableView view{};
        view.sym_count          = kSymCount;
        view.off_count          = kOffCount;
        view.fn_node_count      = kFnNodeCount;
        view.pat_blob           = kPatBlob;
        view.mask_blob          = kMaskBlob;
        view.iat_descs          = reinterpret_cast<const ckit::sig::IatDesc*>(kIatDescs);
        view.iat_count          = std::size(kIatDescs);
        view.str_descs          = reinterpret_cast<const ckit::sig::StrDesc*>(kStrDescs);
        view.str_count          = std::size(kStrDescs);
        view.enable_ctfi        = true;
        view.fn_create_effect   = kFnCreateEffect;
        view.fn_create_trigger  = kFnCreateTrigger;
        view.effect_tok_reg     = ckit::ctfi::kRegR8;
        view.trigger_tok_reg    = ckit::ctfi::kRegRdx;
        view.ctfi_kws           = reinterpret_cast<const ckit::sig::CtfiKwDesc*>(kCtfiKeywords);
        view.ctfi_kw_count      = std::size(kCtfiKeywords);
        view.ctfi_syms          = reinterpret_cast<const ckit::sig::CtfiSymDesc*>(kCtfiSymDescs);
        view.ctfi_sym_count     = std::size(kCtfiSymDescs);
        view.root_entry_aobs    = reinterpret_cast<const ckit::sig::AobDesc*>(kRootEntryAobs);
        view.root_entry_count   = std::size(kRootEntryAobs);
        view.root_body_aobs     = reinterpret_cast<const ckit::sig::AobDesc*>(kRootBodyAobs);
        view.root_body_count    = kRootBodyAobCount;
        view.fallback_aobs      = reinterpret_cast<const ckit::sig::FallbackDesc*>(kFallbackAobs);
        view.fallback_count     = std::size(kFallbackAobs);
        view.call_graph_descs   = reinterpret_cast<const ckit::sig::CallGraphDesc*>(kCallGraphDescs);
        view.call_graph_count   = std::size(kCallGraphDescs);
        view.rip_rel_descs      = reinterpret_cast<const ckit::sig::RipRelDesc*>(kRipRelDescs);
        view.rip_rel_count      = std::size(kRipRelDescs);
        view.table_expands      = tbl_expands;
        view.table_expand_cnt   = std::size(tbl_expands);
        view.fn_to_sym_binds    = reinterpret_cast<const ckit::sig::FnSymBind*>(kFnToSymBinds);
        view.fn_to_sym_count    = std::size(kFnToSymBinds);
        view.vtbl_deref_descs   = reinterpret_cast<const ckit::sig::VtblDerefDesc*>(kVtblDerefDescs);
        view.vtbl_deref_count   = kVtblDerefCount;
        view.mid_site_descs     = reinterpret_cast<const ckit::sig::MidSiteDesc*>(kMidSiteDescs);
        view.mid_site_count     = std::size(kMidSiteDescs);
        view.multi_rev_rdata    = multi_rev;
        view.multi_rev_count    = std::size(multi_rev);
        view.rev_rdata_descs    = reinterpret_cast<const ckit::sig::RevPtrDesc*>(kRevRdataDescs);
        view.rev_rdata_count    = std::size(kRevRdataDescs);
        view.rev_rdata_fn_descs = reinterpret_cast<const ckit::sig::RevPtrDesc*>(kRevRdataFromFnDescs);
        view.rev_rdata_fn_cnt   = kRevRdataFromFnCount;
        view.vtbl_from_slot     = reinterpret_cast<const ckit::sig::RevPtrDesc*>(kVtblFromSlotDescs);
        view.vtbl_from_cnt      = kVtblFromSlotCount;
        view.rev_data_descs     = reinterpret_cast<const ckit::sig::RevPtrDesc*>(kRevDataDescs);
        view.rev_data_count     = std::size(kRevDataDescs);
        view.struct_off_descs   = reinterpret_cast<const ckit::sig::StructOffDesc*>(kStructOffDescs);
        view.struct_off_count   = std::size(kStructOffDescs);

        ckit::sig::SolveStats sst{};
        ckit::sig::SolveTable(pe, view, sym_rvas, off_vals, sst);
        out.tier0_count        = sst.tier0_count;
        out.tier1_count        = sst.tier1_count;
        out.tier2_count        = sst.tier2_count;
        out.tier3_count        = sst.tier3_count;
        out.lazy_fallback_used = sst.lazy_fallback_used;
        out.t0_ms              = sst.t0_ms;
        out.t1_ctfi_ms         = sst.t1_ctfi_ms;
        out.t2_aob_ms          = sst.t2_aob_ms;
        out.t3_graph_ms        = sst.t3_graph_ms;

        if (sym_rvas[SYM_RVA_UpdateGovName_LoopStart] != 0 && sym_rvas[SYM_RVA_Fn_GetAllGovNames] != 0) {
            const uint32_t site = sym_rvas[SYM_RVA_UpdateGovName_LoopStart];
            const uint8_t* sp = pe.RvaToPtr(site, 5);
            uint32_t tgt = 0;
            if (sp && sig_x64::ExtractCallRel32Target(sp, 5, site, tgt) &&
                tgt == sym_rvas[SYM_RVA_Fn_GetAllGovNames]) {
                std::memcpy(extra_blob, sp, 5);
            }
        }
        uint32_t we_fn = 0, we_vtbl = 0;
        WaveGExtras wg{};
        WaveHExtras wh{};
        WaveIExtras wi{};
        WaveJExtras wj{};
        WaveKExtras wk{};
        WaveLExtras wl{};
        WaveMExtras wm{};
        WaveNExtras wn{};
        ResolveWaveEAndGExtras(pe, sym_rvas, is_live_relocated, we_fn, we_vtbl, wg, wh, wi, wj, wk, wl, wm, wn, out.auto_wildcard_rescued);
        std::memcpy(extra_blob + 5,   &we_fn,              4);
        std::memcpy(extra_blob + 9,   &we_vtbl,            4);
        std::memcpy(extra_blob + 13,  &wg.ld_fn,           4);
        std::memcpy(extra_blob + 17,  &wg.act_fn,          4);
        std::memcpy(extra_blob + 21,  &wg.act_ongoing_fn,  4);
        std::memcpy(extra_blob + 25,  &wg.act_min_score_g, 4);
        std::memcpy(extra_blob + 29,  &wg.warscore_fn,     4);
        std::memcpy(extra_blob + 33,  &wg.str_maxfl_fn,    4);
        std::memcpy(extra_blob + 37,  &wg.corerange_fn,    4);
        std::memcpy(extra_blob + 41,  &wh.abs_vtbl,        4);
        std::memcpy(extra_blob + 45,  &wh.lship_vtbl,      4);
        std::memcpy(extra_blob + 49,  &wh.hship_vtbl,      4);
        std::memcpy(extra_blob + 53,  &wh.set_cflag_vtbl,  4);
        std::memcpy(extra_blob + 57,  &wh.set_cflag_fn,    4);
        std::memcpy(extra_blob + 61,  &wh.clr_cflag_vtbl,  4);
        std::memcpy(extra_blob + 65,  &wh.clr_cflag_fn,    4);
        std::memcpy(extra_blob + 69,  &wi.former_col_vtbl, 4);
        std::memcpy(extra_blob + 73,  &wi.is_island_vtbl,  4);
        std::memcpy(extra_blob + 77,  &wi.num_loans_vtbl,  4);
        std::memcpy(extra_blob + 81,  &wi.gov_rank_vtbl,   4);
        std::memcpy(extra_blob + 85,  &wi.norm_hist_vtbl,  4);
        std::memcpy(extra_blob + 89,  &wi.relig_en_vtbl,   4);
        std::memcpy(extra_blob + 93,  &wi.uses_doom_vtbl,  4);
        std::memcpy(extra_blob + 97,  &wi.uses_doom_fn,    4);
        std::memcpy(extra_blob + 101, &wi.estate_db_g,     4);
        std::memcpy(extra_blob + 105, &wj.same_tn_vtbl,        4);
        std::memcpy(extra_blob + 109, &wj.owner_acc_cult_vtbl, 4);
        std::memcpy(extra_blob + 113, &wj.is_part_hre_vtbl,    4);
        std::memcpy(extra_blob + 117, &wj.owner_cult_vtbl,     4);
        std::memcpy(extra_blob + 121, &wj.prov_group_vtbl,     4);
        std::memcpy(extra_blob + 125, &wj.is_rev_vtbl,         4);
        std::memcpy(extra_blob + 129, &wk.power_upkeep_fn,         4);
        std::memcpy(extra_blob + 133, &wk.power_upkeep_base_fn,    4);
        std::memcpy(extra_blob + 137, &wk.max_free_dip_ldr_fn,     4);
        std::memcpy(extra_blob + 141, &wk.cmod_has_mod_fn,         4);
        std::memcpy(extra_blob + 145, &wk.leader_upkeep_cost_g,    4);
        std::memcpy(extra_blob + 149, &wk.upd_tot_dev_fn,          4);
        std::memcpy(extra_blob + 153, &wk.upd_tot_dev_chk_fn,      4);
        std::memcpy(extra_blob + 157, &wk.calc_tot_dev_fn,         4);
        std::memcpy(extra_blob + 161, &wk.dev_cap_g,               4);
        std::memcpy(extra_blob + 165, &wk.upd_tot_dev_e2c_fn,      4);
        std::memcpy(extra_blob + 169, &wk.upd_tot_dev_e34_fn,      4);
        std::memcpy(extra_blob + 173, &wk.e34_min_g,               4);
        std::memcpy(extra_blob + 177, &wk.e34_max_g,               4);
        std::memcpy(extra_blob + 181, &wk.rk_dev_mod_fn,           4);
        std::memcpy(extra_blob + 185, &wk.mod_def_table_g,         4);
        std::memcpy(extra_blob + 189, &wk.upd_pp_fn,               4);
        std::memcpy(extra_blob + 193, &wk.non_sov_subj_holds_vtbl, 4);
        std::memcpy(extra_blob + 197, &wl.ctry_check_rand_ev_fn,        4);
        std::memcpy(extra_blob + 201, &wl.date_get_doy_fn,              4);
        std::memcpy(extra_blob + 205, &wl.ctry_add_mod_list_fn,         4);
        std::memcpy(extra_blob + 209, &wl.trig_is_home_owner_area_vtbl, 4);
        std::memcpy(extra_blob + 213, &wl.trig_is_core_vtbl,            4);
        std::memcpy(extra_blob + 217, &wl.trig_development_vtbl,        4);
        std::memcpy(extra_blob + 221, &wl.trig_has_opinion_vtbl,        4);
        std::memcpy(extra_blob + 225, &wl.token_to_str_fn,              4);
        std::memcpy(extra_blob + 229, &wl.upd_coal_targets_fn,          4);
        std::memcpy(extra_blob + 233, &wl.coal_fbk_b60b80_fn,           4);
        std::memcpy(extra_blob + 237, &wl.vec_push_ptr_cc220_fn,        4);
        std::memcpy(extra_blob + 241, &wl.calc_diplo_rel_slots_fn,      4);
        std::memcpy(extra_blob + 245, &wl.counts_towards_rel_limit_fn,  4);
        std::memcpy(extra_blob + 249, &wl.upd_active_countries_fn,      4);
        std::memcpy(extra_blob + 253, &wl.ai_build_buildings_fn,        4);
        std::memcpy(extra_blob + 257, &wl.count_prov_buildings_fn,      4);
        std::memcpy(extra_blob + 261, &wl.clist_push_tag_fn,            4);
        std::memcpy(extra_blob + 265, &wl.prov_calc_s26_fn,             4);
        std::memcpy(extra_blob + 269, &wl.prov_calc_s33_fn,             4);
        std::memcpy(extra_blob + 273, &wl.s33_a07320_fn,                4);
        std::memcpy(extra_blob + 277, &wm, sizeof(WaveMExtras));
        std::memcpy(extra_blob + 389, &wn, sizeof(WaveNExtras));

        LexerPunctTokens lex_toks{};
        const uint32_t lexer_fn_rva = sym_rvas[SYM_RVA_Fn_LexerGetNextToken]
            ? sym_rvas[SYM_RVA_Fn_LexerGetNextToken]
            : sym_rvas[SYM_kVHookTextLexerGnt_fn];
        (void)ExtractLexerPunctTokens(pe, lexer_fn_rva, lex_toks);
        std::memcpy(extra_blob + 477, &lex_toks, sizeof(LexerPunctTokens));
    }

    if (fail_sym_names && fail_sym_count > 0) {
        for (size_t f = 0; f < fail_sym_count; ++f) {
            const char* target = fail_sym_names[f];
            if (!target) continue;
            for (uint32_t i = 0; i < kSymCount; ++i) {
                if (std::strcmp(kSymNames[i], target) == 0) sym_rvas[i] = 0;
            }
            for (uint32_t i = 0; i < kOffCount; ++i) {
                if (std::strcmp(kOffNames[i], target) == 0) off_vals[i] = 0;
            }
            if (std::strcmp(target, "TOK_LexerGt") == 0) {
                std::memset(extra_blob + 477, 0, 4);
            } else if (std::strcmp(target, "TOK_LexerLt") == 0) {
                std::memset(extra_blob + 481, 0, 4);
            }
        }
    }

    size_t ov_pos = 0u;
    ApplyPreTableOverrides(pe, override_table, sym_rvas, off_vals, out, ov_pos);

    ApplyAllResolvedToEu4(pe, sym_rvas.data(), off_vals.data(), extra_blob,
                          out.total_hooks, out.safe_near_hooks);
    {
        uint32_t we_fn = 0, we_vtbl = 0;
        std::memcpy(&we_fn, extra_blob + 5, 4);
        std::memcpy(&we_vtbl, extra_blob + 9, 4);
        eu4::RVA_Fn_TrigGovAttrBool   = we_fn;
        eu4::RVA_Vtbl_TrigGovAttrBool = we_vtbl;

        WaveGExtras wg{};
        std::memcpy(&wg.ld_fn,           extra_blob + 13, 4);
        std::memcpy(&wg.act_fn,          extra_blob + 17, 4);
        std::memcpy(&wg.act_ongoing_fn,  extra_blob + 21, 4);
        std::memcpy(&wg.act_min_score_g, extra_blob + 25, 4);
        std::memcpy(&wg.warscore_fn,     extra_blob + 29, 4);
        std::memcpy(&wg.str_maxfl_fn,    extra_blob + 33, 4);
        std::memcpy(&wg.corerange_fn,    extra_blob + 37, 4);

        ApplyWaveGHookSpec(pe, wg.ld_fn,        eu4::kHookCalcLibertyDesire);
        ApplyWaveGHookSpec(pe, wg.act_fn,       eu4::kHookAiFmAddAction);
        ApplyWaveGHookSpec(pe, wg.warscore_fn,  eu4::kHookWarCalcWarScore);
        ApplyWaveGHookSpec(pe, wg.str_maxfl_fn, eu4::kHookCalcStrMaxFL);
        ApplyWaveGHookSpec(pe, wg.corerange_fn, eu4::kHookIsProvInCoreRange);
        eu4::RVA_Fn_AiFmIsOngoing  = wg.act_ongoing_fn;
        eu4::RVA_g_AiFmMinActScore = wg.act_min_score_g;

        WaveHExtras wh{};
        std::memcpy(&wh.abs_vtbl,       extra_blob + 41, 4);
        std::memcpy(&wh.lship_vtbl,     extra_blob + 45, 4);
        std::memcpy(&wh.hship_vtbl,     extra_blob + 49, 4);
        std::memcpy(&wh.set_cflag_vtbl, extra_blob + 53, 4);
        std::memcpy(&wh.set_cflag_fn,   extra_blob + 57, 4);
        std::memcpy(&wh.clr_cflag_vtbl, extra_blob + 61, 4);
        std::memcpy(&wh.clr_cflag_fn,   extra_blob + 65, 4);
        eu4::RVA_Vtbl_TrigAbsolutism = wh.abs_vtbl;
        eu4::RVA_Vtbl_TrigLightShip  = wh.lship_vtbl;
        eu4::RVA_Vtbl_TrigHeavyShip  = wh.hship_vtbl;
        eu4::RVA_Vtbl_SetCtryFlagEff = wh.set_cflag_vtbl;
        eu4::RVA_Vtbl_ClrCtryFlagEff = wh.clr_cflag_vtbl;
        eu4::kVHookSetCtryFlagEff.slot_rva = wh.set_cflag_vtbl ? (wh.set_cflag_vtbl + 0x78u) : 0u;
        eu4::kVHookSetCtryFlagEff.fn_rva   = wh.set_cflag_fn;
        eu4::kVHookClrCtryFlagEff.slot_rva = wh.clr_cflag_vtbl ? (wh.clr_cflag_vtbl + 0x78u) : 0u;
        eu4::kVHookClrCtryFlagEff.fn_rva   = wh.clr_cflag_fn;

        WaveIExtras wi{};
        std::memcpy(&wi.former_col_vtbl, extra_blob + 69,  4);
        std::memcpy(&wi.is_island_vtbl,  extra_blob + 73,  4);
        std::memcpy(&wi.num_loans_vtbl,  extra_blob + 77,  4);
        std::memcpy(&wi.gov_rank_vtbl,   extra_blob + 81,  4);
        std::memcpy(&wi.norm_hist_vtbl,  extra_blob + 85,  4);
        std::memcpy(&wi.relig_en_vtbl,   extra_blob + 89,  4);
        std::memcpy(&wi.uses_doom_vtbl,  extra_blob + 93,  4);
        std::memcpy(&wi.uses_doom_fn,    extra_blob + 97,  4);
        std::memcpy(&wi.estate_db_g,     extra_blob + 101, 4);
        eu4::RVA_Vtbl_TrigFormerColonial = wi.former_col_vtbl;
        eu4::RVA_Vtbl_TrigIsIsland       = wi.is_island_vtbl;
        eu4::RVA_Vtbl_TrigNumOfLoans     = wi.num_loans_vtbl;
        eu4::RVA_Vtbl_TrigGovRank        = wi.gov_rank_vtbl;
        eu4::RVA_Vtbl_TrigNormalHist     = wi.norm_hist_vtbl;
        eu4::RVA_Vtbl_TrigIsReligEnabled = wi.relig_en_vtbl;
        eu4::RVA_Vtbl_TrigUsesDoom       = wi.uses_doom_vtbl;
        eu4::RVA_Fn_CtryUsesDoom         = wi.uses_doom_fn;
        eu4::RVA_g_EstateDb              = wi.estate_db_g;

        WaveJExtras wj{};
        std::memcpy(&wj.same_tn_vtbl,        extra_blob + 105, 4);
        std::memcpy(&wj.owner_acc_cult_vtbl, extra_blob + 109, 4);
        std::memcpy(&wj.is_part_hre_vtbl,    extra_blob + 113, 4);
        std::memcpy(&wj.owner_cult_vtbl,     extra_blob + 117, 4);
        std::memcpy(&wj.prov_group_vtbl,     extra_blob + 121, 4);
        std::memcpy(&wj.is_rev_vtbl,         extra_blob + 125, 4);
        eu4::RVA_Vtbl_TrigSameTradeNode   = wj.same_tn_vtbl;
        eu4::RVA_Vtbl_TrigHasOwnerAccCult = wj.owner_acc_cult_vtbl;
        eu4::RVA_Vtbl_TrigIsPartOfHRE     = wj.is_part_hre_vtbl;
        eu4::RVA_Vtbl_TrigOwnerCulture    = wj.owner_cult_vtbl;
        if (eu4::RVA_Vtbl_TrigProvGroup == 0) eu4::RVA_Vtbl_TrigProvGroup = wj.prov_group_vtbl;
        eu4::RVA_Vtbl_TrigIsRevolutionary = wj.is_rev_vtbl;

        WaveKExtras wk{};
        std::memcpy(&wk.power_upkeep_fn,         extra_blob + 129, 4);
        std::memcpy(&wk.power_upkeep_base_fn,    extra_blob + 133, 4);
        std::memcpy(&wk.max_free_dip_ldr_fn,     extra_blob + 137, 4);
        std::memcpy(&wk.cmod_has_mod_fn,         extra_blob + 141, 4);
        std::memcpy(&wk.leader_upkeep_cost_g,    extra_blob + 145, 4);
        std::memcpy(&wk.upd_tot_dev_fn,          extra_blob + 149, 4);
        std::memcpy(&wk.upd_tot_dev_chk_fn,      extra_blob + 153, 4);
        std::memcpy(&wk.calc_tot_dev_fn,         extra_blob + 157, 4);
        std::memcpy(&wk.dev_cap_g,               extra_blob + 161, 4);
        std::memcpy(&wk.upd_tot_dev_e2c_fn,      extra_blob + 165, 4);
        std::memcpy(&wk.upd_tot_dev_e34_fn,      extra_blob + 169, 4);
        std::memcpy(&wk.e34_min_g,               extra_blob + 173, 4);
        std::memcpy(&wk.e34_max_g,               extra_blob + 177, 4);
        std::memcpy(&wk.rk_dev_mod_fn,           extra_blob + 181, 4);
        std::memcpy(&wk.mod_def_table_g,         extra_blob + 185, 4);
        std::memcpy(&wk.upd_pp_fn,               extra_blob + 189, 4);
        std::memcpy(&wk.non_sov_subj_holds_vtbl, extra_blob + 193, 4);

        ApplyWaveGHookSpec(pe, wk.power_upkeep_fn, eu4::kHookGetMonthlyPowerUpkeep);
        eu4::RVA_Fn_PowerUpkeepBase       = wk.power_upkeep_base_fn;
        eu4::RVA_Fn_GetMaxFreeDipLeaders  = wk.max_free_dip_ldr_fn;
        eu4::RVA_Fn_CModHasMod            = wk.cmod_has_mod_fn;
        eu4::RVA_g_LeaderUpkeepCost       = wk.leader_upkeep_cost_g;

        ApplyWaveGHookSpec(pe, wk.upd_tot_dev_fn, eu4::kHookUpdateTotalDev);
        eu4::RVA_Fn_UpdTotDev_Check       = wk.upd_tot_dev_chk_fn;
        eu4::RVA_Fn_CalcTotalDev          = wk.calc_tot_dev_fn;
        eu4::RVA_g_DevCapVal              = wk.dev_cap_g;
        eu4::RVA_Fn_UpdTotDev_E2C         = wk.upd_tot_dev_e2c_fn;
        eu4::RVA_Fn_UpdTotDev_E34         = wk.upd_tot_dev_e34_fn;
        eu4::RVA_g_E34Min                 = wk.e34_min_g;
        eu4::RVA_g_E34Max                 = wk.e34_max_g;

        ApplyWaveGHookSpec(pe, wk.rk_dev_mod_fn, eu4::kHookRkDevMod93F2A0);
        if (eu4::RVA_g_ModDefTable == 0) eu4::RVA_g_ModDefTable = wk.mod_def_table_g;

        ApplyWaveGHookSpec(pe, wk.upd_pp_fn, eu4::kHookUpdatePowerProjection);
        eu4::RVA_Vtbl_TrigNonSovSubjHolds = wk.non_sov_subj_holds_vtbl;

        WaveLExtras wl{};
        std::memcpy(&wl.ctry_check_rand_ev_fn,        extra_blob + 197, 4);
        std::memcpy(&wl.date_get_doy_fn,              extra_blob + 201, 4);
        std::memcpy(&wl.ctry_add_mod_list_fn,         extra_blob + 205, 4);
        std::memcpy(&wl.trig_is_home_owner_area_vtbl, extra_blob + 209, 4);
        std::memcpy(&wl.trig_is_core_vtbl,            extra_blob + 213, 4);
        std::memcpy(&wl.trig_development_vtbl,        extra_blob + 217, 4);
        std::memcpy(&wl.trig_has_opinion_vtbl,        extra_blob + 221, 4);
        std::memcpy(&wl.token_to_str_fn,              extra_blob + 225, 4);
        std::memcpy(&wl.upd_coal_targets_fn,          extra_blob + 229, 4);
        std::memcpy(&wl.coal_fbk_b60b80_fn,           extra_blob + 233, 4);
        std::memcpy(&wl.vec_push_ptr_cc220_fn,        extra_blob + 237, 4);
        std::memcpy(&wl.calc_diplo_rel_slots_fn,      extra_blob + 241, 4);
        std::memcpy(&wl.counts_towards_rel_limit_fn,  extra_blob + 245, 4);
        std::memcpy(&wl.upd_active_countries_fn,      extra_blob + 249, 4);
        std::memcpy(&wl.ai_build_buildings_fn,        extra_blob + 253, 4);
        std::memcpy(&wl.count_prov_buildings_fn,      extra_blob + 257, 4);
        std::memcpy(&wl.clist_push_tag_fn,            extra_blob + 261, 4);
        std::memcpy(&wl.prov_calc_s26_fn,             extra_blob + 265, 4);
        std::memcpy(&wl.prov_calc_s33_fn,             extra_blob + 269, 4);
        std::memcpy(&wl.s33_a07320_fn,                extra_blob + 273, 4);

        ApplyWaveGHookSpec(pe, wl.ctry_check_rand_ev_fn, eu4::kHookCountryCheckRandomEvents);
        eu4::RVA_Fn_DateGetDayOfYear       = wl.date_get_doy_fn;
        ApplyWaveGHookSpec(pe, wl.ctry_add_mod_list_fn,  eu4::kHookCtryAddModList1F0);
        eu4::RVA_Vtbl_TrigIsHomeOwnerArea  = wl.trig_is_home_owner_area_vtbl;
        eu4::RVA_Vtbl_TrigIsCore           = wl.trig_is_core_vtbl;
        eu4::RVA_Vtbl_TrigDevelopment      = wl.trig_development_vtbl;
        eu4::RVA_Vtbl_TrigHasOpinion       = wl.trig_has_opinion_vtbl;
        eu4::RVA_Fn_TokenToStr             = wl.token_to_str_fn;
        ApplyWaveGHookSpec(pe, wl.upd_coal_targets_fn,   eu4::kHookUpdateCoalitionTargets);
        eu4::RVA_Fn_CoalitionFallback      = wl.coal_fbk_b60b80_fn;
        eu4::RVA_Fn_CoalitionPushPtr       = wl.vec_push_ptr_cc220_fn;
        ApplyWaveGHookSpec(pe, wl.calc_diplo_rel_slots_fn, eu4::kHookCalcDiploRelSlots);
        eu4::RVA_Fn_CountsTowardsRelLimit  = wl.counts_towards_rel_limit_fn;
        ApplyWaveGHookSpec(pe, wl.upd_active_countries_fn, eu4::kHookUpdateActiveCountries);
        ApplyWaveGHookSpec(pe, wl.ai_build_buildings_fn,   eu4::kHookAiBuildBuildings);
        ApplyWaveGHookSpec(pe, wl.count_prov_buildings_fn, eu4::kHookCountProvBuildings);
        eu4::RVA_Fn_CListPushTag           = wl.clist_push_tag_fn;
        ApplyWaveGHookSpec(pe, wl.prov_calc_s26_fn,        eu4::kHookProvCalcS26);
        ApplyWaveGHookSpec(pe, wl.prov_calc_s33_fn,        eu4::kHookProvCalcS33);
        eu4::RVA_Fn_S33_A07320             = wl.s33_a07320_fn;

        WaveMExtras wm{};
        std::memcpy(&wm, extra_blob + 277, sizeof(WaveMExtras));
        ApplyWaveGHookSpec(pe, wm.set_army_trad_fn, eu4::kHookSetArmyTradition);
        ApplyWaveGHookSpec(pe, wm.set_navy_trad_fn, eu4::kHookSetNavyTradition);
        eu4::RVA_CtryDailyUpd_FlushSite = wm.daily_flush_site;
        eu4::RVA_CtryDailyUpd_FlushRes  = wm.daily_flush_site ? (wm.daily_flush_site + 8u) : 0u;
        eu4::RVA_CtryDailyUpd_ReasonStr = wm.daily_reason_str;
        eu4::RVA_Fn_CtryCachedDataUpd   = wm.cached_data_upd_fn;
        eu4::OFF_Ctry_RKDirty           = wm.off_ctry_rk_dirty;
        eu4::OFF_Ctry_RKReason          = wm.off_ctry_rk_reason;
        eu4::OFF_Ctry_CachedData        = wm.off_ctry_cached_data;
        eu4::OFF_StaticMods_ArmyTrad    = wm.off_smod_army_trad;
        eu4::OFF_StaticMods_NavyTrad    = wm.off_smod_navy_trad;
        eu4::RVA_RK_BorderDivStart      = wm.rk_border_div_start;
        eu4::RVA_RK_BorderDivExit       = wm.rk_border_div_exit;
        eu4::RVA_RK_Zero1C38Start       = wm.rk_zero_1c38_start;
        eu4::RVA_RK_Zero1C38Exit        = wm.rk_zero_1c38_exit;
        eu4::RVA_RK_Zero2060Start       = wm.rk_zero_2060_start;
        eu4::RVA_RK_Zero2060Exit        = wm.rk_zero_2060_exit;
        ApplyWaveGHookSpec(pe, wm.add_border_prov_fn, eu4::kHookAddBorderProv);
        eu4::RVA_Fn_EffResolveEventTgt  = wm.eff_resolve_et_fn;
        eu4::RVA_g_EventTgtNames        = wm.g_et_names;
        eu4::RVA_g_EventTgtEmptyStr     = wm.g_et_empty_str;
        eu4::RVA_Vtbl_SaveEventTgtEff   = wm.vtbl_save_et_eff;
        eu4::RVA_Fn_SaveEventTgtScope   = wm.fn_save_et_scope;
        eu4::RVA_Vtbl_RemBuildingEff    = wm.vtbl_rem_bldg_eff;
        eu4::kVHookRemBuildingEff.slot_rva = wm.vtbl_rem_bldg_eff ? (wm.vtbl_rem_bldg_eff + 0x78u) : 0u;
        eu4::kVHookRemBuildingEff.fn_rva   = wm.fn_rem_bldg_eff;
        ApplyWaveGHookSpec(pe, wm.rel_has_alliance_fn,     eu4::kHookRelHasAlliance);
        ApplyWaveGHookSpec(pe, wm.diplo_mon_agreements_fn, eu4::kHookDiploMonAgreements);
        eu4::RVA_Fn_TrigIsPartOfHRE     = wm.fn_trig_is_part_hre;
        eu4::RVA_Fn_TrigCulture         = wm.fn_trig_culture;
        ApplyWaveGHookSpec(pe, static_cast<uint32_t>(eu4::RVA_GovAttr7B1A80), eu4::kHookGovAttr7B1A80);

        WaveNExtras wn{};
        std::memcpy(&wn, extra_blob + 389, sizeof(WaveNExtras));
        eu4::kVHookSelectEventOpt.slot_rva = wn.vtbl_sel_ev_opt_slot;
        eu4::kVHookSelectEventOpt.fn_rva   = wn.fn_sel_ev_opt;
        eu4::RVA_Str_EvOptRKReason         = wn.str_evopt_rk_reason;
        eu4::RVA_Fn_ResolveEventHandle     = wn.fn_resolve_ev_handle;
        eu4::RVA_Vtbl_TrigIsNeighborOf     = wn.vtbl_trig_is_neighbor;
        eu4::RVA_Vtbl_TrigDynasty          = wn.vtbl_trig_dynasty;
        eu4::kVHookTrigDynasty.slot_rva    = wn.vtbl_trig_dynasty ? (wn.vtbl_trig_dynasty + 0x30u) : 0u;
        eu4::kVHookTrigDynasty.fn_rva      = wn.fn_trig_dynasty;
        eu4::RVA_Fn_RulerHasDynasty        = wn.fn_ruler_has_dynasty;
        ApplyWaveGHookSpec(pe, wn.fn_get_valid_cbs,       eu4::kHookGetValidCasusBellis);
        eu4::RVA_Fn_GetDatabase1F9210      = wn.fn_get_db_1f9210;
        eu4::RVA_Fn_VecPushTagDFDE0        = wn.fn_vec_push_tag_dfde0;
        ApplyWaveGHookSpec(pe, wn.fn_rebel_short_circuit, eu4::kHookRebelShortCircuit);
        eu4::RVA_Fn_CalcTotalUnrest        = wn.fn_calc_total_unrest;
        eu4::RVA_Fn_RebelAddA85650         = wn.fn_rebel_add_a85650;
        ApplyWaveGHookSpec(pe, wn.fn_hre_emperor_access,  eu4::kHookHreEmperorAccess);
        ApplyWaveGHookSpec(pe, wn.fn_has_mil_acc_overlord, eu4::kHookHasMilAccessOverlord);
        ApplyWaveGHookSpec(pe, wn.fn_calc_unit_type_str,  eu4::kHookCalcUnitTypeStrength);
        ApplyWaveGHookSpec(pe, wn.fn_get_last_core_act,   eu4::kHookGetLastCoreActivity);
        ApplyWaveGHookSpec(pe, wn.fn_prov_calc_s27,       eu4::kHookProvCalcS27);
        ApplyWaveGHookSpec(pe, wn.fn_border_stamp_rebuild, eu4::kHookBorderStampRebuild);
        ApplyWaveGHookSpec(pe, wn.fn_calc_ae,             eu4::kHookCalcAggressiveExp);
        eu4::RVA_g_AeCacheEts              = wn.g_ae_cache_ets;

        LexerPunctTokens lex_toks{};
        std::memcpy(&lex_toks, extra_blob + 477, sizeof(LexerPunctTokens));
        eu4::TOK_LexerGt = lex_toks.tok_gt;
        eu4::TOK_LexerLt = lex_toks.tok_lt;
    }

    if (out.from_cache) {
        ApplyBodyContractsWarm(extra_blob + kExtraBaseBytes, out, body_contract_mode);
    } else {
        ApplyBodyContractsCold(pe, out, body_contract_mode, extra_blob + kExtraBaseBytes);
    }

    ApplyPostContractOverrides(pe, override_table, out, ov_pos);

    std::vector<uint32_t> caps_sym_rvas = sym_rvas;
    SyncPostContractHooksToSymRvas(caps_sym_rvas);

    for (uint32_t i = 0; i < kSymCount; ++i) {
        if (sym_rvas[i] != 0) {
            ++out.resolved_symbols;
        } else {
            ++out.unresolved_symbols;
            out.missing_names.push_back(kSymNames[i]);
        }
    }
    for (uint32_t i = 0; i < kOffCount; ++i) {
        if (off_vals[i] != 0) {
            ++out.resolved_offsets;
        } else {
            out.missing_names.push_back(kOffNames[i]);
        }
    }

    EvaluateSubsystemCaps(caps_sym_rvas, off_vals, extra_blob, eu4::TOK_LexerGt, eu4::TOK_LexerLt, out.caps);
    out.caps.all_resolved = (out.unresolved_symbols == 0 && out.resolved_offsets == out.total_offsets &&
                             eu4::TOK_LexerGt != 0u && eu4::TOK_LexerLt != 0u);
    g_active_caps = out.caps;

    if (use_cache && !out.from_cache && out.caps.core_engine && out.caps.all_resolved) {
        sig_engine::RvaDiskCache::Save(
            cache_cfg, pe.timestamp, pe.size_of_image, pe.checksum, cache_sig_hash,
            sym_rvas, off_vals, extra_blob, sizeof(extra_blob));
    }

    QueryPerformanceCounter(&t_cur);
    out.elapsed_ms = QpcMs(t_start, t_cur, freq);

    if (out.auto_wildcard_rescued > 0u) {
        _snprintf_s(
            out.summary, sizeof(out.summary), _TRUNCATE,
            "PE=0x%X/ts=0x%X | %s | syms=%u/%u offs=%u/%u hooks=%u/%u | auto_wildcard_rescued=%u | %.2fms (T0=%.1f AOB=%.1f CTFI=%.1f Graph=%.1f)",
            pe.size_of_image, pe.timestamp,
            out.from_cache ? "CACHE_HIT" : "COLD_SCAN",
            out.resolved_symbols, out.total_symbols,
            out.resolved_offsets, out.total_offsets,
            out.safe_near_hooks, out.total_hooks,
            out.auto_wildcard_rescued,
            out.elapsed_ms, out.t0_ms, out.t2_aob_ms, out.t1_ctfi_ms, out.t3_graph_ms);
    } else {
        _snprintf_s(
            out.summary, sizeof(out.summary), _TRUNCATE,
            "PE=0x%X/ts=0x%X | %s | syms=%u/%u offs=%u/%u hooks=%u/%u | %.2fms (T0=%.1f AOB=%.1f CTFI=%.1f Graph=%.1f)",
            pe.size_of_image, pe.timestamp,
            out.from_cache ? "CACHE_HIT" : "COLD_SCAN",
            out.resolved_symbols, out.total_symbols,
            out.resolved_offsets, out.total_offsets,
            out.safe_near_hooks, out.total_hooks,
            out.elapsed_ms, out.t0_ms, out.t2_aob_ms, out.t1_ctfi_ms, out.t3_graph_ms);
    }

    return out.caps.core_engine;
}

}

bool ResolveAllEu4Symbols(uintptr_t module_base,
                          const wchar_t* cache_dir,
                          SigResolveReport& out,
                          bool is_live_relocated,
                          uint8_t body_contract_mode,
                          bool allow_parallel_live) {
    return RunResolveInternal(module_base, cache_dir, out, is_live_relocated, nullptr, 0,
                              body_contract_mode, nullptr, 0u, allow_parallel_live);
}

bool ResolveAllEu4SymbolsWithOverrides(uintptr_t module_base,
                                       const wchar_t* cache_dir,
                                       SigResolveReport& out,
                                       bool is_live_relocated,
                                       const char* override_json_text,
                                       size_t override_json_len,
                                       uint8_t body_contract_mode) {
    return RunResolveInternal(module_base, cache_dir, out, is_live_relocated, nullptr, 0,
                              body_contract_mode, override_json_text, override_json_len);
}

bool DumpEu4BodyContractsHeader(uintptr_t module_base,
                                bool is_live_relocated,
                                const char* out_header_path) {
    if (!out_header_path || !out_header_path[0]) return false;
    sig_engine::PeView pe{};
    if (!pe.InitFromMappedImage(module_base, is_live_relocated)) return false;

    std::vector<sig_engine::BodyContractDumpRow> rows;
#define EU4_COLLECT_CONTRACT(nm, hs, dh1, dh2, bh1, bh2) \
    rows.push_back(sig_engine::BodyContractDumpRow{nm, #hs, static_cast<uint32_t>(eu4::hs.rva), 0u, dh1, bh1, dh2, bh2});
    EU4_BODY_CONTRACT_SLOTS(EU4_COLLECT_CONTRACT)
#undef EU4_COLLECT_CONTRACT

    sig_engine::BodyContractDumpOptions opts{};
    opts.game_label     = "EU4";
    opts.macro_name     = "EU4_BODY_CONTRACT_SLOTS";
    opts.refresh_cmd    = "test_offline.exe --dump-contracts <path/to/eu4.exe> <out_header.h>";
    opts.format_comment = "X(name, hook_spec, disp_hash_1, disp_hash_2, body_hash_1, body_hash_2)";
    if (!sig_engine::DumpBodyContractsHeader(pe, rows.data(), rows.size(), out_header_path, opts)) {
        return false;
    }

    FILE* fp = nullptr;
    if (fopen_s(&fp, out_header_path, "ab") != 0 || !fp) return false;
    std::fprintf(fp, "\n// Format: X(name, vhook_spec, disp_hash_1, disp_hash_2, body_hash_1, body_hash_2)\n");
    std::fprintf(fp, "#define EU4_VTABLE_BODY_CONTRACT_SLOTS(X) \\\n");

    std::vector<sig_engine::BodyContractDumpRow> vrows;
#define EU4_COLLECT_VTABLE_CONTRACT(nm, vhs, dh1, dh2, bh1, bh2) \
    vrows.push_back(sig_engine::BodyContractDumpRow{nm, #vhs, static_cast<uint32_t>(eu4::vhs.fn_rva), 0u, dh1, bh1, dh2, bh2});
    EU4_VTABLE_BODY_CONTRACT_SLOTS(EU4_COLLECT_VTABLE_CONTRACT)
#undef EU4_COLLECT_VTABLE_CONTRACT
    for (size_t i = 0; i < vrows.size(); ++i) {
        const auto& r = vrows[i];
        const auto d = r.rva ? sig_engine::ComputeFunctionBodyContract(pe, r.rva, r.max_bytes)
                             : sig_engine::BodyContractDigest{};
        const uint64_t sec_dh = (r.prev_disp_h1 != 0ULL && r.prev_disp_h1 != d.disp_hash)
                                    ? r.prev_disp_h1
                                    : ((r.prev_disp_h2 != 0ULL && r.prev_disp_h2 != d.disp_hash) ? r.prev_disp_h2 : 0ULL);
        const uint64_t sec_bh = (r.prev_body_h1 != 0ULL && r.prev_body_h1 != d.body_hash)
                                    ? r.prev_body_h1
                                    : ((r.prev_body_h2 != 0ULL && r.prev_body_h2 != d.body_hash) ? r.prev_body_h2 : 0ULL);
        const char* cont = (i + 1u < vrows.size()) ? " \\" : "";
        std::fprintf(fp, "    X(\"%s\", %s, 0x%016llXULL, 0x%016llXULL, 0x%016llXULL, 0x%016llXULL)%s\n",
                     r.name, r.binding_expr,
                     static_cast<unsigned long long>(d.disp_hash),
                     static_cast<unsigned long long>(sec_dh),
                     static_cast<unsigned long long>(d.body_hash),
                     static_cast<unsigned long long>(sec_bh),
                     cont);
    }

    std::fclose(fp);
    return true;
}

bool ResolveAllEu4SymbolsWithFaults(uintptr_t module_base,
                                    SigResolveReport& out,
                                    bool is_live_relocated,
                                    const char* const* fail_sym_names,
                                    size_t fail_sym_count) {
    return RunResolveInternal(module_base, nullptr, out, is_live_relocated, fail_sym_names, fail_sym_count, 1u);
}

bool IsSubsystemForceDisabled(const char* name) {
    return g_active_overrides.matched_pe && g_active_overrides.IsSubsystemForceDisabled(name);
}

const SubsystemCaps& GetActiveCaps() {
    return g_active_caps;
}

}
