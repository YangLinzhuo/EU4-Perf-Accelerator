#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "fixed_point.h"
#include "msvc_layout.h"
#include "hook_spec.h"

namespace eu4 {

inline uintptr_t RVA_g_GameState       = 0x233FE78;
inline uintptr_t RVA_g_CountryMgr      = 0x233D8D0;
inline uintptr_t RVA_g_LocalVarMap     = 0x1FD5F48;
inline uintptr_t RVA_g_LocalVarDepth   = 0x1FD5FA8;
inline uintptr_t RVA_g_TokenMap        = 0x2326720;
inline uintptr_t RVA_g_TokenTableInit  = 0x2357B30;
inline uintptr_t RVA_g_DynTokensBeg    = 0x242B8A0;
inline uintptr_t RVA_g_DynTokensEnd    = 0x242B8A8;
inline uintptr_t RVA_Vtbl_MemoryStream = 0x1DC0358;
inline uintptr_t RVA_Fn_LexerQuotedStr = 0x170DF00;
inline uintptr_t RVA_Fn_TokenMapLookup = 0x6E4880;
inline uintptr_t RVA_Fn_CrtIsspace     = 0x1A5B23C;

inline uintptr_t RVA_EffGetSrcProvId   = 0x5EDAD0;
inline uintptr_t RVA_EffGetSrcCountry  = 0x5ED880;
inline uintptr_t RVA_TrigGetSrcProvId  = 0xB97B40;
inline uintptr_t RVA_TrigGetSrcCountry = 0xB979B0;
inline uintptr_t RVA_CScope_Ctor       = 0x6F7140;
inline uintptr_t RVA_CScope_Dtor       = 0x947F0;
inline uintptr_t RVA_ReadFixedPoint    = 0x170F620;
inline uintptr_t RVA_ReadError         = 0x170A080;
inline uintptr_t RVA_ProvAddTempMod    = 0x9F9DE0;
inline uintptr_t RVA_ProvRemTempMod    = 0x9F9CC0;
inline uintptr_t RVA_ProvCalcRevolt    = 0xA255D0;
inline uintptr_t RVA_ProvCalcMod       = 0x9F9500;
inline uintptr_t RVA_g_ProvGroupMgr    = 0x233FED8;
inline uintptr_t RVA_g_DiploCondMgr    = 0x242BBA0;
inline uintptr_t RVA_g_EmptyDiploCond  = 0x233FE30;
inline uintptr_t RVA_LookupProvGroup   = 0x885310;
inline uintptr_t RVA_LookupRegion      = 0x8843B0;
inline uintptr_t RVA_LookupArea        = 0x885270;
inline uintptr_t RVA_ProvGetFlagDate   = 0xA2E8D0;
inline uintptr_t RVA_Fn_GetProvData9AA80 = 0x9AA80;
inline uintptr_t RVA_Fn_CtryD18Query     = 0xD72920;
inline uintptr_t RVA_CheckDlcFlag      = 0xCFC70;
inline uintptr_t RVA_ResolveTargetScope = 0x6F7060;
inline uintptr_t RVA_GetCountryGov     = 0x40A6D0;
inline uintptr_t RVA_GovCheck7AC920    = 0x7AC920;
inline uintptr_t RVA_GetOverlord       = 0x3D79F0;
inline uintptr_t RVA_GovAttr7B1A80     = 0x7B1A80;
inline uintptr_t RVA_GovRef7A6020      = 0x7A6020;
inline uintptr_t RVA_GovRef7A6650      = 0x7A6650;
inline uintptr_t RVA_Fn_GetDefaultGov  = 0x798DC0;
inline uintptr_t RVA_Fn_GetFallbackGov = 0x7A73C0;
inline uintptr_t RVA_Fn_GovNoEstates   = 0x7ACC80;
inline uintptr_t RVA_Fn_GetAllGovNames = 0x79B620;
inline uintptr_t RVA_Fn_GetGovCategory = 0x7B2790;
inline uintptr_t RVA_Fn_ResolveRelig   = 0x6FCFB0;
inline uintptr_t RVA_Fn_ResolveReligGrp = 0x6FD230;
inline uintptr_t RVA_Fn_ResolveCult    = 0x6FD2C0;
inline uintptr_t RVA_Fn_ResolveCultGrp = 0x6FD520;
inline uintptr_t RVA_UpdateGovName_LoopStart = 0x3165D0;
inline uintptr_t RVA_UpdateGovName_Exit      = 0x316638;
inline uintptr_t RVA_HasDlcEval        = 0xCC6140;
inline uintptr_t RVA_GetDateYear       = 0xCFD70;
inline uintptr_t RVA_CtryGetTolCore    = 0x3003B0;
inline uintptr_t RVA_Fn_ExportEval1    = 0x6A9230;
inline uintptr_t RVA_Fn_ExportEval2    = 0x6A9810;
inline uintptr_t RVA_Vtbl_ExportVarEff = 0x1CA1158;
inline uintptr_t RVA_Vtbl_CEventScope  = 0x1C38158;
inline uintptr_t RVA_Vtbl_CModifier    = 0x1C57288;
inline uintptr_t RVA_Vtbl_CModArr      = 0x1C37FA0;

inline uintptr_t RVA_Vtbl_SetVarEff       = 0x1C92BB0;
inline uintptr_t RVA_Vtbl_ChangeVarEff    = 0x1C92C48;
inline uintptr_t RVA_Vtbl_SubVarEff       = 0x1C92CE0;
inline uintptr_t RVA_Vtbl_MulVarEff       = 0x1C92D78;
inline uintptr_t RVA_Vtbl_DivVarEff       = 0x1C91F88;
inline uintptr_t RVA_Vtbl_IfEff           = 0x1C8E970;
inline uintptr_t RVA_Vtbl_EveryProvEff    = 0x1C96340;
inline uintptr_t RVA_Vtbl_EveryOwnedEff   = 0x1C97228;
inline uintptr_t RVA_Vtbl_ProvGroupEff    = 0x1CA3120;
inline uintptr_t RVA_Vtbl_ProvGroup2Eff   = 0x1CA31B8;
inline uintptr_t RVA_Vtbl_RegionEff       = 0x1CA34B0;
inline uintptr_t RVA_Vtbl_WhileEff        = 0x1C9C268;
inline uintptr_t RVA_Vtbl_CustomTooltip   = 0x1C9C588;
inline uintptr_t RVA_Vtbl_AddProvModEff   = 0x1C99EA0;
inline uintptr_t RVA_Vtbl_RemProvModEff   = 0x1C94C48;
inline uintptr_t RVA_Vtbl_AddCtryModEff   = 0x1C99270;
inline uintptr_t RVA_Vtbl_RemCtryModEff   = 0x1C948A8;
inline uintptr_t RVA_Vtbl_CheckVarTrig    = 0x1D07FF8;
inline uintptr_t RVA_Vtbl_IsEqVarTrig     = 0x1D174F0;
inline uintptr_t RVA_Vtbl_VarArithTrig    = 0x1D07570;
inline uintptr_t RVA_Vtbl_HasProvFlag     = 0x1CFC1D0;
inline uintptr_t RVA_Vtbl_HasCountryFlag  = 0x1CFBD00;
inline uintptr_t RVA_Vtbl_HasProvModTrig  = 0x1D17DB0;
inline uintptr_t RVA_Vtbl_HasCtryModTrig  = 0x1D17F40;
inline uintptr_t RVA_Vtbl_AnyProvTrig     = 0x1CFDA80;
inline uintptr_t RVA_Vtbl_OrTrig          = 0x1D04E60;
inline uintptr_t RVA_Vtbl_NotTrig         = 0x1D04F60;
inline uintptr_t RVA_Vtbl_EstateEff1      = 0x1CA0D20;
inline uintptr_t RVA_Vtbl_EstateEff2      = 0x1C9E678;
inline uintptr_t RVA_Vtbl_AndBoolWrap     = 0x1D07670;
inline uintptr_t RVA_Vtbl_ScopeSwitchTrig = 0x1D076F0;
inline uintptr_t RVA_Vtbl_HasDlcTrig      = 0x1D172B0;
inline uintptr_t RVA_Vtbl_TrigGovReform   = 0x1D07830;
inline uintptr_t RVA_Vtbl_TrigGovAttr     = 0x1D05760;
inline uintptr_t RVA_Vtbl_TrigGovAttrBool = 0; // RVA (0x1CF7490, CGovAttrBoolTrigger)
inline uintptr_t RVA_Vtbl_TrigGovFlag     = 0x1CF3168;
inline uintptr_t RVA_Vtbl_TrigOverlordB   = 0x1CF3AE8;
inline uintptr_t RVA_Vtbl_TrigCtryInt     = 0x1D079F0;
inline uintptr_t RVA_Vtbl_TrigProvPtr     = 0x1CF2668;
inline uintptr_t RVA_Vtbl_TrigIsYear      = 0x1D04660;
inline uintptr_t RVA_Vtbl_TrigAi          = 0x1CF49E8;
inline uintptr_t RVA_Vtbl_TrigIsAtWar     = 0x1D04248;
inline uintptr_t RVA_Vtbl_TrigIsSubject   = 0x1CF38E8;
inline uintptr_t RVA_Vtbl_HasGlobalFlag   = 0x1CFC140;
inline uintptr_t RVA_Vtbl_TrigReligTol    = 0x1D18DC0;
inline uintptr_t RVA_Vtbl_TrigIsCapital   = 0x1CF8510;
inline uintptr_t RVA_Vtbl_TrigAlways      = 0x1D042C8;
inline uintptr_t RVA_Vtbl_TrigOwnedBy     = 0x1CFFB80;
inline uintptr_t RVA_Vtbl_TrigIsCity      = 0x1CF2E68;
inline uintptr_t RVA_Vtbl_TrigIsCityRaw   = 0x1CFC4C0;
inline uintptr_t RVA_Vtbl_TrigIsColony    = 0x1CFCA80;
inline uintptr_t RVA_Vtbl_TrigProv958Bit6 = 0x1CFC900;
inline uintptr_t RVA_Vtbl_TrigProvBit3    = 0x1CFCA00;
inline uintptr_t RVA_Vtbl_TrigProvPtr550  = 0x1D00280;
inline uintptr_t RVA_Vtbl_TrigProvPtr388  = 0x1CFC880;
inline uintptr_t RVA_Vtbl_TrigHasBuilding = 0x1CF9D10;
inline uintptr_t RVA_Vtbl_TrigProvId      = 0x1CF4CE8;
inline uintptr_t RVA_Vtbl_TrigExistsTag   = 0x1D07230;
inline uintptr_t RVA_Vtbl_TrigTag         = 0x1CFFE00;
inline uintptr_t RVA_Vtbl_TrigSubjOfType  = 0x1D06860;
inline uintptr_t RVA_Vtbl_TrigSubjOfType1 = 0x1D069A0;
inline uintptr_t RVA_Vtbl_TrigGovernment  = 0x1CFE7C0;
inline uintptr_t RVA_Vtbl_TrigReligion    = 0x1CFEE80;
inline uintptr_t RVA_Vtbl_TrigReligGroup  = 0x1CFEF00;
inline uintptr_t RVA_Vtbl_TrigCulture     = 0x1D07A70;
inline uintptr_t RVA_Vtbl_TrigCultGroup   = 0x1D18EC0;
inline uintptr_t RVA_Vtbl_GovNameAndTrig  = 0x1C38010;
inline uintptr_t RVA_Vtbl_SetProvFlagEff  = 0x1C99618;
inline uintptr_t RVA_Vtbl_ClrProvFlagEff  = 0x1C98918;
inline uintptr_t RVA_Vtbl_SetGlobFlagEff  = 0x1C989B8;
inline uintptr_t RVA_Vtbl_ClrGlobFlagEff  = 0x1C98A58;
inline uintptr_t RVA_Vtbl_ProvList6783E0  = 0x1C98300;
inline uintptr_t RVA_Vtbl_ScopeSwitchEff  = 0x1D23B38;
inline uintptr_t RVA_Vtbl_TrigSwitchEff   = 0x1CA1288;
inline uintptr_t RVA_Vtbl_TrigInstProg    = 0x1D06AE0;
inline uintptr_t RVA_Vtbl_TrigHadProvFlag = 0x1CFC260;
inline uintptr_t RVA_Vtbl_TrigArea        = 0x1CFB190;
inline uintptr_t RVA_Vtbl_TrigProv42C     = 0x1D035C8;
inline uintptr_t RVA_Vtbl_TrigCtryIdea    = 0x1D19040;
inline uintptr_t RVA_Vtbl_TrigProvEstate  = 0x1D16118;
inline uintptr_t RVA_Vtbl_TrigRelig2      = 0x1D19A50;
inline uintptr_t RVA_Vtbl_TrigCtryE1C     = 0x1D02D88;
inline uintptr_t RVA_Vtbl_TrigRulerAdm    = 0x1D00980;
inline uintptr_t RVA_Vtbl_TrigRulerDip    = 0x1CFFF00;
inline uintptr_t RVA_Vtbl_TrigRulerMil    = 0x1CFFE80;
inline uintptr_t RVA_Vtbl_TrigCtryD18_6   = 0x1CFE8C0;
inline uintptr_t RVA_Vtbl_TrigCtryD18_5   = 0x1CFEB40;
inline uintptr_t RVA_Vtbl_TrigCtry1C7C    = 0x1D07D70;
inline uintptr_t RVA_Fn_AndTrigEval       = 0xB98200;

constexpr uintptr_t OFF_GameState_Provinces  = 0x1CA8;
constexpr uintptr_t OFF_GameState_AllProvs   = 0x1CD8;
constexpr uintptr_t OFF_GameState_AllProvCnt = 0x1CE4;
constexpr uintptr_t OFF_GameState_Date       = 0x1DD0;
constexpr uintptr_t OFF_Province_Stride      = 0x2E10;
constexpr uintptr_t OFF_Province_Flags1      = 0x1C8;
constexpr uintptr_t OFF_Province_Flags2      = 0x208;
constexpr uintptr_t OFF_Province_Variables   = 0x238;
constexpr uintptr_t OFF_CountryMgr_Array     = 0x118;
constexpr uintptr_t OFF_Country_Flags1       = 0x280;
constexpr uintptr_t OFF_Country_Flags2       = 0x300;
constexpr uintptr_t OFF_Country_Variables    = 0x330;
constexpr uintptr_t OFF_Country_OwnedProvs   = 0x1330;

using eng::abi::MsvcString;
using eng::hook::HookSpec;
using eng::hook::VTableHookSpec;

inline VTableHookSpec kVHookSetVarEff       = {"SetVarEff",       0x1C92C28, 0x663200};
inline VTableHookSpec kVHookChangeVarEff    = {"ChangeVarEff",    0x1C92CC0, 0x6636D0};
inline VTableHookSpec kVHookSubVarEff       = {"SubVarEff",       0x1C92D58, 0x663C40};
inline VTableHookSpec kVHookMulVarEff       = {"MulVarEff",       0x1C92DF0, 0x6641B0};
inline VTableHookSpec kVHookDivVarEff       = {"DivVarEff",       0x1C92000, 0x664740};
inline VTableHookSpec kVHookRoundVarEff     = {"RoundVarEff",     0x1C92098, 0x664D30};
inline VTableHookSpec kVHookSqrtVarEff      = {"SqrtVarEff",      0x1C92130, 0x665340};
inline VTableHookSpec kVHookModVarEff       = {"ModVarEff",       0x1C91DA0, 0x665B60};
inline VTableHookSpec kVHookCheckVarTrig    = {"CheckVarTrig",    0x1D08028, 0xCA45A0};
inline VTableHookSpec kVHookIsEqVarTrig     = {"IsEqVarTrig",     0x1D17520, 0xCA4F40};
inline VTableHookSpec kVHookVarArithTrig    = {"VarArithTrig",    0x1D075A0, 0xB9AEA0};
inline VTableHookSpec kVHookWriteMembers    = {"WriteMembers",    0x1D1EAF8, 0xD7C500};
inline VTableHookSpec kVHookReadMember      = {"ReadMember",      0x1D1EB08, 0xD7C7F0};
inline VTableHookSpec kVHookProvWriteMem    = {"ProvWriteMem",    0x1CD6650, 0x9D6E60};
inline VTableHookSpec kVHookCountryWriteMem = {"CountryWriteMem", 0x1C574B0, 0x2DC6B0};
inline VTableHookSpec kVHookOrTrig          = {"COrTrigger",      0x1D04E90, 0xB985B0};
inline VTableHookSpec kVHookNotTrig         = {"CNotTrigger",     0x1D04F90, 0xB98910};
inline VTableHookSpec kVHookIfEff           = {"CIfEffect",       0x1C8E9E8, 0xDD6570};
inline VTableHookSpec kVHookEveryProvEff    = {"CEveryProvEff",   0x1C963B8, 0x6367A0};
inline VTableHookSpec kVHookEveryOwnedEff   = {"CEveryOwnedEff",  0x1C972A0, 0x63C2B0};
inline VTableHookSpec kVHookProvGroupEff    = {"CProvGroupEff",   0x1CA3198, 0x635040};
inline VTableHookSpec kVHookProvGroup2Eff   = {"CProvGroup2Eff",  0x1CA3230, 0x632B60};
inline VTableHookSpec kVHookRegionEff       = {"CRegionEffect",   0x1CA3528, 0x631450};
inline VTableHookSpec kVHookProvList6783E0  = {"CProvList6783E0", 0x1C98378, 0x6783E0};
inline VTableHookSpec kVHookWhileEff        = {"CWhileEffect",    0x1C9C2E0, 0xDD5FE0};
inline VTableHookSpec kVHookAddProvModEff   = {"AddProvModEff",   0x1C99F18, 0x60C230};
inline VTableHookSpec kVHookRemProvModEff   = {"RemProvModEff",   0x1C94CC0, 0x60FEE0};
inline VTableHookSpec kVHookAddCtryModEff   = {"AddCtryModEff",   0x1C992E8, 0x60D3B0};
inline VTableHookSpec kVHookRemCtryModEff   = {"RemCtryModEff",   0x1C94920, 0x610280};
inline VTableHookSpec kVHookHasProvModTrig  = {"HasProvModTrig",  0x1D17DE0, 0xC50340};
inline VTableHookSpec kVHookHasCtryModTrig  = {"HasCtryModTrig",  0x1D17F70, 0xC4E960};
inline VTableHookSpec kVHookAnyProvTrig     = {"CAnyProvTrig",    0x1CFDAB0, 0xC1F860};
inline VTableHookSpec kVHookHasProvFlag     = {"HasProvFlag",     0x1CFC200, 0xC4DB60};
inline VTableHookSpec kVHookHasCountryFlag  = {"HasCountryFlag",  0x1CFBD30, 0xC49DC0};
inline VTableHookSpec kVHookFlagsReadMember = {"FlagsReadMember", 0x1C57540, 0x737390};
inline VTableHookSpec kVHookExportVarEff    = {"ExportVarEff",    0x1CA11D0, 0x6A6F00};
inline VTableHookSpec kVHookLocResolve      = {"LocResolveProp",  0x1C45BC8, 0x1FBAB0};
inline VTableHookSpec kVHookAndBoolWrap     = {"AndBoolWrap",     0x1D076A0, 0xB99B30};
inline VTableHookSpec kVHookScopeSwitchTrig = {"ScopeSwitchTrig", 0x1D07720, 0xB98DF0};
inline VTableHookSpec kVHookScopeSwitchEff  = {"ScopeSwitchEff",  0x1D23BB0, 0xDD2D40};
inline VTableHookSpec kVHookTriggerSwitchEff = {"TrigSwitchEff",  0x1CA1300, 0x69EF60};
inline VTableHookSpec kVHookTextLexerGnt    = {"CTextLexer_Gnt",  0x1DBF960, 0x170E700};

inline HookSpec kHookReadFixedPoint = {
    "ReadFixedPoint", 0x170F620, 15, 8,
    {0x40, 0x53, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8D, 0x71, 0x04, 0x48, 0x8B, 0xFA}
};
inline uintptr_t RVA_Fn_PhysfsFileTimeToUnix = 0x1A05220;
inline uintptr_t RVA_Fn_PhysfsSetErr         = 0x19F8510;
inline uintptr_t RVA_Fn_PhysfsWinErrMap      = 0x1A06990;
inline HookSpec kHookPhysfsPlatformStat = {
    "Physfs_Stat", 0x1A061D0, 16, 7,
    {0x40, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0xB0, 0x02, 0x00, 0x00}
};
inline HookSpec kHookPhysfsPlatformOpenRead = {
    "Physfs_OpenRead", 0x1A06840, 15, 6,
    {0x40, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8D, 0x6C, 0x24, 0x40}
};
inline HookSpec kHookPhysfsPlatformDelete = {
    "Physfs_Delete", 0x1A05860, 14, 5,
    {0x40, 0x55, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8D, 0x6C, 0x24, 0x20}
};
inline uintptr_t RVA_Fn_PhysfsReadBytes = 0x19F8150;
inline uintptr_t RVA_Fn_Md5Update       = 0x1723520;
inline HookSpec kHookCalcChecksumHashFile = {
    "CalcChecksum_HashFile", 0x171E330, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56}
};
inline HookSpec kHookZipDeflateStream = {
    "Zip_DeflateStream", 0x153C790, 15, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x68, 0x18, 0x48, 0x89, 0x70, 0x20}
};
inline HookSpec kHookZipExtractFile = {
    "Zip_ExtractFile", 0x153BCE0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline uintptr_t RVA_g_GfxContext         = 0x23494B8;
constexpr uintptr_t OFF_GameState_HasRender  = 0x1E00;
constexpr uintptr_t OFF_GameState_Speed      = 0x1E08;
constexpr uintptr_t OFF_GameState_LastRender = 0x1E20;
constexpr uintptr_t OFF_App_Minimized        = 0x2F9;
constexpr uintptr_t OFF_App_RunInBackground  = 0x32B;
constexpr uintptr_t OFF_Gfx_DeviceReady      = 0x530;
inline HookSpec kHookAppUpdateOneFrame = {
    "App_UpdateOneFrame", 0x14C25A0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18}
};
inline HookSpec kHookYieldToRender = {
    "YieldToRender", 0x769EA0, 14, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x4C, 0x89, 0x40, 0x18, 0x55, 0x56, 0x57}
};
inline HookSpec kHookInGameRender = {
    "InGameIdler_Render", 0x8183B0, 14, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55}
};
inline HookSpec kHookGetRelativeStrength = {
    "Country_GetRelStrength", 0x3AE8F0, 15, 5,
    {0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline HookSpec kHookProvGetTax = {
    "Prov_GetTax", 0xA0D6B0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookProvGetProd = {
    "Prov_GetProd", 0xA0DFF0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookProvGetManp = {
    "Prov_GetManp", 0xA0DB50, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookProvCalcModInvalid = {
    "Prov_CalcMod", 0x9F9500, 11, 6,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0xB8, 0x90, 0x24, 0x00, 0x00}
};
inline HookSpec kProbeHasMilAccess = {
    "Probe_HasMilAccess", 0x368560, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kProbeGetFortLevel = {
    "Probe_GetFortLevel", 0xA0E860, 15, 5,
    {0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kProbeUpdateBorderDist = {
    "Probe_UpdateBorderDist", 0x2D0B30, 15, 9,
    {0x88, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kProbeProvGetDev = {
    "Probe_ProvGetDev", 0xA0D180, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kProbeProvGetUnrest = {
    "Probe_ProvGetUnrest", 0xA07320, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x57, 0x41, 0x56}
};
inline uintptr_t RVA_g_2dWidgetDrawCount = 0x23494D0;
inline HookSpec kProbeOutlinerUpdate = {
    "Probe_OutlinerUpdate", 0x128CD30, 15, 5,
    {0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline uintptr_t RVA_CalcMod_SlotTable120  = 0x1CCC340;
inline uintptr_t RVA_CalcMod_LoopSite      = 0x093D579;

inline uintptr_t RVA_GfxDX9_SetVB          = 0x1FD1198;
inline uintptr_t RVA_GfxDX9_SetIB          = 0x1FD11E0;
inline uintptr_t RVA_GfxDX9_SetConst       = 0x1FD11E8;
inline uintptr_t RVA_GfxDX9_SetTex         = 0x1FD11F0;
inline uintptr_t RVA_GfxDX9_SetScissor     = 0x1FD12A8;
inline uintptr_t RVA_GfxDX9_CreateCtx      = 0x1FD12D8;
inline uintptr_t RVA_GfxDX9_Reset          = 0x1FD12F8;
inline uintptr_t RVA_GfxDX9_Present        = 0x1FD1300;

inline HookSpec kHookDiploSetRelEntry = {
    "Diplo_SetRelEntry", 0x28D810, 16, 5,
    {0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0xC1, 0xEA, 0x20}
};
inline HookSpec kHookDiploClear = {
    "Diplo_Clear", 0x28A020, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18}
};
inline HookSpec kHookCtryRebuildAtWar = {
    "Ctry_RebuildAtWar", 0x363D30, 14, 5,
    {0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline HookSpec kHookCtryUpdateWarLists = {
    "Ctry_UpdateWarLists", 0x363F40, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x20}
};
inline HookSpec kHookCtrySetOverlord = {
    "Ctry_SetOverlord", 0x3663B0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookCtryInit = {
    "Ctry_Init", 0x2E3AC0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20}
};
inline HookSpec kHookCtryMonthlySerial = {
    "Ctry_MonthlySerial", 0x2F36C0, 15, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x44, 0x88, 0x40, 0x18, 0x48, 0x89, 0x48, 0x08}
};
inline HookSpec kHookGSInitSavegame = {
    "GS_InitSavegame", 0x7751B0, 15, 5,
    {0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookProvSetFortMaint = {
    "Prov_SetFortMaint", 0xA0FCC0, 16, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x0F, 0xB6, 0x81, 0xF4, 0x08, 0x00, 0x00, 0x48, 0x8B, 0xD9}
};
inline HookSpec kHookGovMechUiGuard = {
    "GovMechUI_Guard", 0x13B54A0, 15, 5,
    {0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline uintptr_t RVA_Str_GovMechBg = 0x1D7FA78;
inline HookSpec kHookClimateWinter = {
    "Climate_UpdateWinter", 0xA5AB80, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18}
};
inline HookSpec kHookProvPruneMods = {
    "Prov_PruneExpiredMods", 0x9F6FD0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41}
};
inline HookSpec kProbeCtryUpdEstates = {
    "Probe_CtryUpdEstates", 0x37C730, 15, 5,
    {0x44, 0x88, 0x44, 0x24, 0x18, 0x88, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55}
};
inline HookSpec kProbeCtryTrdRouteClr = {
    "Probe_CtryTrdRouteClr", 0x2EE070, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x56, 0x57, 0x41, 0x56, 0x48}
};
inline HookSpec kProbeMonthRebelFac = {
    "Probe_MonthRebelFac", 0xA255D0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kProbeAiForeignMin = {
    "Probe_AiForeignMin", 0x13D4C0, 15, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x50, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55}
};
inline uintptr_t RVA_Fn_MsvcStrAssign        = 0x095110;
inline HookSpec kHookMetaCond = {
    "Meta_ApplyCond", 0xDB1410, 15, 5,
    {0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline HookSpec kHookMetaParam = {
    "Meta_ApplyParam", 0xDB1800, 15, 5,
    {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10}
};

inline HookSpec kHookEventCanTrigger = {
    "EventCanTrigger", 0x6EE2C0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18}
};

inline uintptr_t RVA_Fn_GetTopOverlord     = 0x3D7C00;
inline uintptr_t RVA_Fn_SameContOrDist     = 0x9FABE0;
inline uintptr_t RVA_Fn_GetTordesillas     = 0xA47DB0;
inline uintptr_t RVA_Fn_RkCheck2C6370      = 0x2C6370;
inline uintptr_t RVA_Fn_AiCalcProvValOne   = 0x187C00;
inline uintptr_t RVA_Fn_AiParFor191F30     = 0x191F30;
inline uintptr_t RVA_Fn_AiCommitProvVal    = 0x17E630;
inline uintptr_t RVA_Fn_GovHarmCheck7B30D0 = 0x7B30D0;
inline uintptr_t RVA_Fn_CtryCheck40A790    = 0x40A790;
inline uintptr_t RVA_Fn_AiCheck099E40      = 0x099E40;
inline uintptr_t RVA_g_DlcFlag_187CE4      = 0x233FF30;

inline uintptr_t RVA_RK_OuterLoopTop       = 0x941480;
inline uintptr_t RVA_RK_OuterLoopResume    = 0x941488;
inline uintptr_t RVA_RK_OuterLoopDone      = 0x9420AE;
inline uintptr_t RVA_RK_OuterFastSite      = 0x94152D;
inline uintptr_t RVA_RK_OuterFallback      = 0x941532;
inline uintptr_t RVA_RK_InnerLoopStart     = 0x941DC7;
inline uintptr_t RVA_RK_InnerLoopResume    = 0x941DCC;
inline uintptr_t RVA_RK_InnerLoopEnd       = 0x941FD7;
inline uintptr_t RVA_RK_InnerLoopEndNext   = 0x941FDC;
inline uintptr_t RVA_AI_HarmLoopStart      = 0x188C3B;
inline uintptr_t RVA_AI_HarmLoopEnd        = 0x188CA8;
inline uintptr_t RVA_RelLoop1_Start        = 0x2F3F58;
inline uintptr_t RVA_RelLoop1_Exit         = 0x2F40A5;
inline uintptr_t RVA_Fn_RelLoop1_A6BCF0    = 0xA6BCF0;
inline uintptr_t RVA_Fn_RelLoop1_A6BEE0    = 0xA6BEE0;
inline uintptr_t RVA_g_TagExcl0            = 0x233D8A4;
inline uintptr_t RVA_g_TagExcl1            = 0x233D8D8;
inline uintptr_t RVA_g_TagExcl2            = 0x233D8DC;
inline uintptr_t RVA_RelLoop2_Start        = 0x2F40E0;
inline uintptr_t RVA_RelLoop2_Resume       = 0x2F40E5;
inline uintptr_t RVA_RelLoop2_Exit         = 0x2F4217;
inline uintptr_t RVA_Fn_RelLoop2_A67550    = 0xA67550;
inline uintptr_t RVA_Fn_RelLoop2_A70000    = 0xA70000;
inline uintptr_t RVA_WarRepLoop_Start      = 0x2F73C5;
inline uintptr_t RVA_WarRepLoop_Resume     = 0x2F73CC;
inline uintptr_t RVA_WarRepLoop_Exit       = 0x2F75C8;
inline uintptr_t RVA_LoopC2C6F_Start       = 0x2F60F1;
inline uintptr_t RVA_LoopC2C6F_Resume      = 0x2F6100;
inline uintptr_t RVA_LoopC2C6F_Exit        = 0x2F614F;
inline uintptr_t RVA_CalcMod_Clear1_Start  = 0x327F7F;
inline uintptr_t RVA_CalcMod_Clear1_Resume = 0x327F86;
inline uintptr_t RVA_CalcMod_Clear1_Skip   = 0x327F9B;
inline uintptr_t RVA_CalcMod_Clear2_Start  = 0x93D146;
inline uintptr_t RVA_CalcMod_Clear2_Resume = 0x93D14D;
inline uintptr_t RVA_CalcMod_Clear2_Skip   = 0x93D160;
inline uintptr_t RVA_Fn_CalcMod_Dtor93AE10 = 0x93AE10;
inline uintptr_t RVA_Fn_CalcMod_Ctor939EF0 = 0x939EF0;

inline HookSpec kHookRefreshKnowledge = {
    "RefreshKnowledge", 0x93FE30, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookUpdateTruce = {
    "CRel_UpdateTruce", 0xA675B0, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookRelCheckA758C0 = {
    "CRel_CheckA758C0", 0xA758C0, 16, 6,
    {0x40, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x3D, 0x63, 0xA6, 0x8C, 0x01, 0x00, 0x48, 0x8B, 0xF9}
};
inline HookSpec kHookRelUndA6BCF0 = {
    "CRel_UndA6BCF0", 0xA6BCF0, 16, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B, 0x19, 0x4C, 0x8B, 0xD9, 0x48, 0x8B, 0x51, 0x10}
};
inline HookSpec kHookCtryCheck35A470 = {
    "Ctry_Check35A470", 0x35A470, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57}
};
inline HookSpec kHookEstateUpdatePriv = {
    "Estate_UpdPriv71E000", 0x71E000, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline HookSpec kHookAiCalcProvVal = {
    "AI_CalcProvVal", 0x187AD0, 15, 6,
    {0x40, 0x55, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8D, 0x6C, 0x24, 0x20, 0x48, 0x89, 0x5D, 0x48}
};
inline HookSpec kHookProvSetOwner = {
    "ProvSetOwner", 0xA00270, 14, 5,
    {0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57}
};
inline HookSpec kHookProvSetOwner2 = {
    "ProvSetOwner2", 0x9E3210, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookProvSetOwner3 = {
    "ProvSetOwner3", 0xA23D70, 14, 7,
    {0x40, 0x55, 0x56, 0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x05, 0xFA, 0xC0, 0x91, 0x01}
};
inline HookSpec kHookProvSetReligion = {
    "ProvSetReligion", 0xA15C60, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x55, 0x57, 0x41, 0x56}
};
inline HookSpec kHookProvAddCore = {
    "ProvAddCore", 0xA05770, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookProvRemCore = {
    "ProvRemCore", 0xA062D0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10}
};
inline HookSpec kHookProvXferClaim = {
    "ProvXferClaim", 0xA067D0, 13, 5,
    {0x4C, 0x89, 0x44, 0x24, 0x18, 0x53, 0x55, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20}
};
inline HookSpec kHookProvAddClaim = {
    "ProvAddClaim", 0xA069C0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookProvRemClaim = {
    "ProvRemClaim", 0xA06E50, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10}
};

inline uintptr_t kCompoundEffFnRva = 0x5ED800;
inline uintptr_t kCompoundEffSlots[8] = {
    0x1C9A518, 0x1C9C248, 0x1C9C698, 0x1C9E5C0,
    0x1CA2740, 0x1CA2EA0, 0x1CA3B20, 0x1D23B18
};
inline uint8_t kGovNameLoopBytes[5] = {0xE8, 0x4B, 0x50, 0x48, 0x00};

inline HookSpec kHookDailyUpdate = {
    "DailyUpdate", 0x758430, 15, 5,
    {0x48, 0x8B, 0xC4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline HookSpec kHookDailySub = {
    "DailySub", 0x75BBE0, 15, 5,
    {0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookMonthlySub = {
    "MonthlySub", 0x75D690, 14, 5,
    {0x88, 0x54, 0x24, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};

inline HookSpec kHookGetFromScope = {
    "GetFromScope", 0xD7CE90, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookGetVariable = {
    "GetVariable", 0xD7C3B0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x30}
};
inline HookSpec kHookSetVariable = {
    "SetVariable", 0xD7C450, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookHasVariable = {
    "HasVariable", 0xD7C330, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x83, 0x7A, 0x18, 0x10}
};
inline HookSpec kHookProvReset = {
    "ProvReset", 0x9DCC10, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20}
};
inline HookSpec kHookCountryReset = {
    "CountryReset", 0x2E1A30, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookMapClear = {
    "MapClear_417110", 0x417110, 14, 6,
    {0x40, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x83, 0x79, 0x10, 0x00, 0x48, 0x8B, 0xF1}
};
inline HookSpec kHookNativeMut1 = {
    "NativeMut_2385F0", 0x2385F0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookNativeMut2 = {
    "NativeMut_963B10", 0x963B10, 15, 5,
    {0x48, 0x89, 0x4C, 0x24, 0x08, 0x53, 0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline HookSpec kHookNativeMut3 = {
    "NativeMut_9CFDC0", 0x9CFDC0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline HookSpec kHookNativeMut4 = {
    "NativeMut_9630C0", 0x9630C0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20}
};
inline HookSpec kHookChangeTags = {
    "ChangeTags", 0x763B70, 14, 5,
    {0x4C, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57}
};

inline HookSpec kHookAndTrig = {
    "CAndTrigger", 0xB98200, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20}
};

inline HookSpec kHookFlagsSet = {
    "CFlags_Set", 0x7371F0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x44, 0x89, 0x44, 0x24, 0x18, 0x66, 0x89, 0x54, 0x24, 0x10}
};
inline HookSpec kHookFlagsClear = {
    "CFlags_Clear", 0x7372F0, 15, 7,
    {0x4C, 0x8B, 0x51, 0x10, 0x4C, 0x8B, 0xC9, 0x48, 0x8B, 0x49, 0x18, 0x4D, 0x8B, 0xC2, 0x4C}
};
inline HookSpec kHookFlagsClearAll = {
    "CFlags_ClearAll", 0x43F200, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x40}
};

inline HookSpec kHookCountryCalcMod = {
    "CountryCalcMod", 0x327DC0, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookRecalcEstate = {
    "RecalcEstate", 0x720620, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x48, 0x83, 0xEC, 0x20}
};
inline HookSpec kHookEstateIsValid = {
    "Estate_IsValid", 0x723120, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookGovReformIsPotential = {
    "GovRef_IsPot", 0x7A5880, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookGovReformIsValid = {
    "GovRef_IsValid", 0x7A5AE0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline uintptr_t RVA_Fn_CalcStrMaxFL     = 0x93CA70;
inline uintptr_t RVA_Fn_CalcStrCur       = 0x93C790;
inline uintptr_t RVA_Const_RelStrBase    = 0x1FD3B38;
inline uintptr_t RVA_Const_RelStrSubjWt  = 0x1FD2E68;
inline uintptr_t RVA_Const_RelStrAllyWt  = 0x1FD3A98;
inline uintptr_t RVA_Fn_DbgLoggerInst    = 0x14D4C80;
inline uintptr_t RVA_Fn_ProvModCalc36    = 0x960330;
inline uintptr_t RVA_Fn_GetStaticMods    = 0x8ECEC0;
inline uintptr_t RVA_Fn_StrTidy          = 0x95660;
inline uintptr_t RVA_Fn_VecDtor08EAC0    = 0x8EAC0;
inline uintptr_t RVA_Fn_VecDtor094300    = 0x94300;
inline uintptr_t RVA_Fn_VecDtor0943E0    = 0x943E0;
inline uintptr_t RVA_Fn_VecDtor094E60    = 0x94E60;
inline uintptr_t RVA_Tbl_ProvCalc36      = 0x1CD0430;
inline uintptr_t RVA_g_TagReb            = 0x233D8A4;
inline uintptr_t RVA_g_TagPir            = 0x233D8D8;
inline uintptr_t RVA_g_TagNat            = 0x233D8DC;
inline uintptr_t RVA_g_ModHookMgr        = 0x2358080;
inline uintptr_t RVA_Fn_OpNew            = 0x1A332D4;
inline uintptr_t RVA_Fn_CopyStaticMod    = 0x1EE0F0;
inline uintptr_t RVA_Fn_CModAddScaled    = 0x8EA1E0;
inline uintptr_t RVA_Fn_CModAddRef       = 0x8EA420;
inline uintptr_t RVA_Fn_CModAddOwned     = 0x8EA610;
inline uintptr_t RVA_Fn_CModScale        = 0x8EA920;
inline uintptr_t RVA_Fn_SmallArrInsert   = 0x8F6AC0;
inline uintptr_t RVA_Fn_SmallArrResize   = 0x1B2370;
inline uintptr_t RVA_Fn_VecStrClear      = 0x215610;
inline uintptr_t RVA_Fn_VecStrAssign     = 0x1EEBC0;
inline uintptr_t RVA_Fn_VecU32Reserve    = 0x15BDF0;
inline HookSpec kHookCopyStaticModAssign = {
    "CopyStaticModAssign", 0x329EE0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xDA, 0x48, 0x8B, 0xF9}
};
inline HookSpec kHookValidateReforms = {
    "ValidateReforms", 0x7B2940, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x44, 0x88, 0x4C, 0x24, 0x20, 0x44, 0x88, 0x44, 0x24, 0x18, 0x48}
};
inline HookSpec kHookDiploActionCond = {
    "DiploActionCond", 0x4EBDB0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookNewDiploVisible = {
    "NewDiploVisible", 0xAC95A0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookNewDiploAllowed = {
    "NewDiploAllowed", 0xAC8F10, 15, 5,
    {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x55, 0x53, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline HookSpec kHookNewDiploAIWill = {
    "NewDiploAIWill", 0xAC8200, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline uintptr_t RVA_Fn_DisasterDbInst   = 0x47CF20;
inline uintptr_t RVA_Fn_RngSeed14C7420   = 0x14C7420;
inline uintptr_t RVA_Str_CountryCpp      = 0x1C57BA8;
inline uintptr_t RVA_Str_ProgressSuf     = 0x1C66360;
inline uintptr_t RVA_Fn_StartDisaster    = 0x3E0AB0;
inline uintptr_t RVA_Fn_FireOnEnd943D00  = 0x943D00;
inline uintptr_t RVA_g_FireOnEndMgr      = 0x242BD68;
inline uintptr_t RVA_Fn_StrCtorCStr      = 0x95240;
inline uintptr_t RVA_Fn_StrAppend        = 0x932F0;
inline uintptr_t RVA_Fn_SetVarD7C450     = 0xD7C450;
inline HookSpec kHookMonProg3E0C30 = {
    "Mon_Progress", 0x3E0C30, 16, 5,
    {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xAC}
};
inline HookSpec kHookCtryMod34D160 = {
    "CtryMod_34D160", 0x34D160, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x50}
};
inline HookSpec kHookCtryMod34DEA0 = {
    "CtryMod_34DEA0", 0x34DEA0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B, 0xF9}
};
inline HookSpec kHookCtryMod2E1670 = {
    "CtryMod_2E1670", 0x2E1670, 17, 5,
    {0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x28}
};
inline uintptr_t RVA_Vtbl_TrigHasInstitution = 0x1CF59A8;
inline uintptr_t RVA_Fn_TrigHasInstitution   = 0xCE76F0;
inline HookSpec kHookMercCanHire = {
    "MercCanHire", 0x8FCC00, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20}
};
inline HookSpec kHookAddAvailMercs = {
    "AddAvailMercs", 0x411270, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline uintptr_t RVA_Fn_DiploTrigGetTag      = 0xC782F0;
inline uintptr_t RVA_Vtbl_TrigAnyOwnedProv   = 0x1CFCF00;
inline uintptr_t RVA_Vtbl_TrigTechLevel      = 0x1D18D00;
inline uintptr_t RVA_Vtbl_TrigIsRnw          = 0x1CC9CE8;
inline uintptr_t RVA_Vtbl_TrigIsFemale       = 0x1CFF800;
inline uintptr_t RVA_Vtbl_TrigHasConsort     = 0x1CF8110;
inline uintptr_t RVA_Vtbl_TrigSubjHolds      = 0x1CC9BE8;
inline uintptr_t RVA_Vtbl_TrigWarWith        = 0x1CF7310;
inline uintptr_t RVA_Vtbl_TrigDefWarWith     = 0x1CF7290;
inline uintptr_t RVA_Vtbl_TrigOffWarWith     = 0x1CF7410;
inline uintptr_t RVA_Vtbl_TrigAllianceWith   = 0x1CF4268;
inline uintptr_t RVA_Vtbl_TrigIsRevTarget    = 0x1D01AC8;
inline uintptr_t RVA_Vtbl_TrigControlledBy   = 0x1D18980;
inline uintptr_t RVA_Vtbl_TrigGreatPowerRank = 0x1CF3E68;
inline VTableHookSpec kVHookAnyCountryTrig      = { "VT_AnyCountry",     0x1CFA240, 0xC611E0 };
inline VTableHookSpec kVHookAnyKnownCountryTrig = { "VT_AnyKnownCtry",   0x1CFAE40, 0xC60B10 };

using eng::fixed::FixedAdd;
using eng::fixed::FixedSub;
using eng::fixed::FixedMul;
using eng::fixed::FixedDiv;
using eng::fixed::FixedRound;
using eng::fixed::FixedMod;
using eng::fixed::FixedSqrt;

struct DecodedDate {
    int year;
    int month;
    int day;
};

inline uintptr_t RVA_Vtbl_EventScope      = 0x1C38158;
inline uintptr_t RVA_g_GlobalMap          = 0x233FED8;
inline uintptr_t RVA_g_RebelCfg           = 0x233FEA0;
inline uintptr_t RVA_g_ProfEnabled        = 0x233FF24;
inline uintptr_t RVA_g_ProfDisabled       = 0x233FED6;
inline uintptr_t RVA_g_IdeaTechDiscount   = 0x233F6D4;
inline uintptr_t RVA_g_EstateHappyThresh  = 0x233F7BC;
inline uintptr_t RVA_g_EstateNeutralThr   = 0x233F724;
inline uintptr_t RVA_g_ProfMinLow         = 0x2357D38;
inline uintptr_t RVA_g_ProfMaxLow         = 0x2357D40;
inline uintptr_t RVA_g_ProfMinHi          = 0x2357D48;
inline uintptr_t RVA_g_ProfMaxHi          = 0x2357D50;

inline uintptr_t RVA_Fn_GetInfScale       = 0x717910;
inline uintptr_t RVA_Fn_ScopeRootCtor     = 0x94590;
inline uintptr_t RVA_Fn_GetInf            = 0x71A520;
inline uintptr_t RVA_Fn_IsModHidden       = 0x8EAE50;
inline uintptr_t RVA_Fn_CModAssign        = 0x8EA2D0;
inline uintptr_t RVA_Fn_AgendaName        = 0x725380;
inline uintptr_t RVA_Fn_CModSetName       = 0x46F3F0;
inline uintptr_t RVA_Fn_IsModDlcDis       = 0x43F000;
inline uintptr_t RVA_Fn_GetTradeGoodDb    = 0xD33000;
inline uintptr_t RVA_Fn_TradeGoodChk      = 0xD32E50;
inline uintptr_t RVA_Fn_GetProfMgr        = 0x955900;
inline uintptr_t RVA_Fn_GetTechMgr        = 0x9B240;
inline uintptr_t RVA_Fn_GetDateYear       = 0xCFD70;

inline uintptr_t RVA_Fn_IsOverseas        = 0x9FABE0;
inline uintptr_t RVA_Fn_GetSubjectType    = 0x3D79F0;
inline uintptr_t RVA_Fn_BorderPreSync     = 0x2D0A00;
inline uintptr_t RVA_Fn_SetBorderDist     = 0x2D2120;
inline uintptr_t RVA_Fn_ResolveRebel      = 0x14CF730;
inline uintptr_t RVA_Fn_ProvGetUnrest     = 0xA07320;

inline uintptr_t RVA_Fn_TrigGovRef        = 0xD135C0;
inline uintptr_t RVA_Fn_TrigGovAttr       = 0xD10C70;
inline uintptr_t RVA_Fn_TrigGovAttrBool   = 0; // RVA (0x0C89720, CGovAttrBoolTrigger::v[6])
inline uintptr_t RVA_Fn_TrigGovFlag       = 0xCB1FA0;
inline uintptr_t RVA_Fn_TrigOverlordB     = 0xC983B0;
inline uintptr_t RVA_Fn_TrigCtryInt       = 0xD17F70;
inline uintptr_t RVA_Fn_TrigProvPtr       = 0xCD8E40;
inline uintptr_t RVA_Fn_TrigIsYear        = 0xBBE5C0;
inline uintptr_t RVA_Fn_TrigAi            = 0xC96E00;
inline uintptr_t RVA_Fn_TrigIsAtWar       = 0xBCA2D0;
inline uintptr_t RVA_Fn_TrigIsSubj        = 0xC98CE0;
inline uintptr_t RVA_Fn_TrigHasGlobFlag   = 0xC4D500;
inline uintptr_t RVA_Fn_TrigReligTol      = 0xC1A010;
inline uintptr_t RVA_Fn_TrigIsCapital     = 0xCA8030;
inline uintptr_t RVA_Fn_TrigIsCityRaw     = 0xC3F070;
inline uintptr_t RVA_Fn_TrigIsColony      = 0xC3F760;
inline uintptr_t RVA_Fn_TrigProv958Bit6   = 0xC41D00;
inline uintptr_t RVA_Fn_TrigProvBit3      = 0xC3FDC0;
inline uintptr_t RVA_Fn_TrigProvPtr550    = 0xC42560;
inline uintptr_t RVA_Fn_TrigProvPtr388    = 0xC416E0;
inline uintptr_t RVA_Fn_TrigHasBuilding   = 0xC52D30;
inline uintptr_t RVA_Fn_TrigProvId        = 0xC9D7A0;
inline uintptr_t RVA_Fn_TrigExistsTag     = 0xC10930;
inline uintptr_t RVA_Fn_TrigInstProg      = 0xCE7E00;
inline uintptr_t RVA_Fn_TrigHadPFlag      = 0xC4E130;
inline uintptr_t RVA_Fn_TrigArea          = 0xC56920;
inline uintptr_t RVA_Fn_TrigNumOfCities   = 0xBF4730;
inline uintptr_t RVA_Fn_TrigHasAnyDis     = 0xCD9F50;
inline uintptr_t RVA_Fn_TrigIsEoC         = 0xCF8080;
inline uintptr_t RVA_Fn_TrigCurrentAge    = 0xCF4960;
inline uintptr_t RVA_Fn_TrigContinent     = 0xC54B30;
inline uintptr_t RVA_Fn_TrigIsMonth       = 0xBBE940;
inline uintptr_t RVA_Fn_LookupContinent   = 0x8820B0;
inline uintptr_t RVA_Fn_CModGetVal        = 0x8E6BD0;
inline uintptr_t RVA_Fn_ExportLiteral     = 0x6A8C90;
inline uintptr_t RVA_Fn_ExportProvMap     = 0x6A87D0;
inline uintptr_t RVA_Fn_ExportCtryMap     = 0x6A7AF0;

inline uintptr_t RVA_Vtbl_TrigNumOfCities = 0x1D00FC8;
inline uintptr_t RVA_Vtbl_TrigHasAnyDis   = 0x1CF3068;
inline uintptr_t RVA_Vtbl_TrigIsEoC       = 0x1CF1018;
inline uintptr_t RVA_Vtbl_TrigCurrentAge  = 0x1D052E0;
inline uintptr_t RVA_Vtbl_TrigContinent   = 0x1CFB310;
inline uintptr_t RVA_Vtbl_TrigIsMonth     = 0x1D045E0;
inline uintptr_t RVA_Vtbl_ChangeBaseDev   = 0x1C9F228;
inline uintptr_t RVA_Vtbl_EveryCountry    = 0x1C96E00;

inline VTableHookSpec kVHookChangeBaseDevEff = { "VT_ChangeBaseDev",  0x1C9F2A0, 0x61CB50 };
inline VTableHookSpec kVHookEveryCountryEff  = { "VT_EveryCountry",   0x1C96E78, 0x638E80 };

inline HookSpec kHookUpdateTriggeredMods = {
    "Ctry_UpdTrigMods", 0x2EC1D0, 14, 5,
    {0x88, 0x54, 0x24, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookCTrigModEval = {
    "CTrigMod_Eval", 0xD2F6B0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookGetLoyaltyEquil = {
    "Estate_GetLoyEquil", 0x719280, 15, 7,
    {0x48, 0x8B, 0xC4, 0x4C, 0x89, 0x48, 0x20, 0x4C, 0x89, 0x40, 0x18, 0x48, 0x89, 0x50, 0x10}
};
inline HookSpec kHookDiploAddActive = {
    "Diplo_AddActive", 0x4E12F0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x44, 0x88, 0x44, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x56}
};

inline uintptr_t RVA_Fn_LexerGetNextToken = 0x170E700;
inline uintptr_t RVA_g_CrtHeap            = 0x233D850;
inline uintptr_t RVA_Iat_HeapFree         = 0x1B663D0;
inline uintptr_t RVA_Iat_HeapAlloc        = 0x1B66570;
inline uintptr_t RVA_Iat_HeapReAlloc      = 0x1B665B8;
inline uintptr_t RVA_Iat_HeapSize         = 0x1B665C8;

inline uintptr_t RVA_Fn_GfxDX9_Present    = 0x16D4DB0;
inline uintptr_t RVA_Fn_GfxDX9_CreateCtx  = 0x16D8ED0;
inline uintptr_t RVA_Fn_GfxDX9_Reset      = 0x16D4A40;
inline uintptr_t RVA_Fn_GfxDX9_SetScissor = 0x16D8D30;
inline uintptr_t RVA_Fn_GfxDX9_SetIB      = 0x16D70D0;
inline uintptr_t RVA_Fn_GfxDX9_SetVB      = 0x16D6890;
inline uintptr_t RVA_Fn_GfxDX9_SetConst   = 0x16D71B0;
inline uintptr_t RVA_Fn_GfxDX9_SetTex     = 0x16D8560;

inline uintptr_t RVA_g_Dlc_A64            = 0x233FF54;
inline uintptr_t RVA_g_Dlc_A62            = 0x233FF58;
inline uintptr_t RVA_g_Dlc_A63            = 0x233FF5C;
inline uintptr_t RVA_g_Dlc_A65            = 0x233FF60;
inline uintptr_t RVA_g_Dlc_A66            = 0x233FF50;
inline uintptr_t RVA_g_Dlc_A68            = 0x233FED4;
inline uintptr_t RVA_g_Dlc_A67            = 0x233FF94;
inline uintptr_t RVA_g_Dlc_A69            = 0x233FF64;
inline uintptr_t RVA_g_Dlc_A6A            = 0x233FF40;
inline uintptr_t RVA_g_Dlc_A6C            = 0x233FF30;
inline uintptr_t RVA_g_Dlc_A6B            = 0x233FF68;

inline uintptr_t RVA_Fn_TrigAlways        = 0x2C6A20;
inline uintptr_t RVA_Fn_CalcModSlot7      = 0x92DD70;
inline uintptr_t RVA_Fn_GetTrigModMgr     = 0xD2FC40;
inline uintptr_t RVA_Vtbl_TrigMissionComp = 0x1D062E0;
inline uintptr_t RVA_Fn_TrigMissionComp   = 0xD0CBB0;

inline size_t OFF_Idler_PopupCount      = 0x88;
inline size_t OFF_Idler_DialogCount     = 0xA0;
inline size_t OFF_Idler_DeltaTime       = 0x310;
inline size_t OFF_Idler_App             = 0x330;
inline size_t OFF_Idler_PopupMgr        = 0x418;
inline size_t OFF_Idler_PendingAutoSave = 0x588;
inline size_t OFF_Idler_PendingSaveSync = 0x589;
inline size_t OFF_Idler_GfxContext      = 0x11C0;
inline size_t OFF_Idler_LobbyChat       = 0x12E0;
inline size_t OFF_Idler_MenuConsole     = 0x12F0;
inline size_t OFF_Idler_ShownEventsBeg  = 0x19F8;

inline uintptr_t RVA_Fn_GameStateUpdate = 0x757AD0;
inline uintptr_t RVA_Fn_HasBlockingPop  = 0x7E01B0;
inline HookSpec kHookInGameIdle = {
    "InGameIdle", 0x8137C0, 14, 6,
    {0x48, 0x8B, 0xC4, 0x88, 0x50, 0x10, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55}
};
inline HookSpec kHookAlertMgrUpdate = {
    "AlertMgrUpdate", 0xDF5860, 15, 5,
    {0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookTopBarUpdate = {
    "TopBarUpdate", 0x1435530, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41}
};
inline HookSpec kHookHREStripUpdate = {
    "HREStripUpdate", 0x80C9F0, 16, 5,
    {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C}
};
inline HookSpec kHookUpdateSession = {
    "UpdateSession", 0x20F810, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xF9, 0x48, 0x8B, 0x81}
};

inline uintptr_t RVA_Fn_DailyTbb1Dlc    = 0x975110;
inline uintptr_t RVA_Fn_ProvCalcTradePw = 0xA20CA0;
inline uintptr_t RVA_MonSub_PostLoopN2  = 0x75DD80;
inline uintptr_t RVA_MonSub_PostLoopEnd = 0x75DE0F;
inline HookSpec kHookDailyTbb1 = {
    "DailyTbb1_SpyFavors", 0x2F99E0, 9, 6,
    {0x40, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B, 0xF9}
};
inline HookSpec kHookDailyProvTbb2 = {
    "DailyProvTbb2_Coastal", 0x780770, 16, 6,
    {0x40, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x49, 0x8B, 0x38, 0x48, 0x8B, 0x47, 0x28, 0xF6, 0x80, 0x28}
};
inline HookSpec kHookProvCalcS12 = {
    "ProvCalcS12_Monuments", 0x95DFF0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20}
};
inline HookSpec kHookProvCalcS15 = {
    "ProvCalcS15_DevManp", 0x95ECB0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56}
};
inline HookSpec kHookProvCalcS21 = {
    "ProvCalcS21_Autonomy", 0x95FA50, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x56, 0x41, 0x56, 0x41, 0x57, 0x48}
};
inline HookSpec kHookProvCalcS22 = {
    "ProvCalcS22_TradeMRTC", 0x95E190, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x20, 0x55, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x29}
};
inline HookSpec kHookProvUpdTradePow = {
    "ProvUpdTradePower", 0xA21650, 16, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x33, 0xC0, 0x4C, 0x8D, 0x4C, 0x24, 0x50, 0x89, 0x44, 0x24}
};
inline HookSpec kHookDailyProvTbb1 = {
    "DailyProvTbb1_MTTH", 0x9F4B40, 16, 5,
    {0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54}
};

inline uintptr_t RVA_AppRun_SetAffinityCall = 0x14C2DB4;
inline uintptr_t RVA_g_ThreadPoolMain       = 0x242B8E0;
inline uintptr_t RVA_g_ThreadPoolLowPrio    = 0x242B950;
inline HookSpec kHookThreadPoolInit = {
    "ThreadPool_Init", 0x1712F50, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline HookSpec kHookThreadPoolWorker = {
    "ThreadPool_WorkerEntry", 0x1712D40, 9, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9}
};
inline HookSpec kHookParallelFor = {
    "ParallelFor_1798A0", 0x1798A0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55}
};
inline HookSpec kHookParallelWait2 = {
    "ParallelWait2_179E90", 0x179E90, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x20, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B, 0xF9, 0x48, 0x83, 0xC1}
};

inline uintptr_t RVA_Fn_NakamaSendInt     = 0x165F690;
inline uintptr_t RVA_Fn_ReaderMacro       = 0x170AA00;
inline uintptr_t RVA_Fn_Base64Decode      = 0x17262D0;
inline uintptr_t RVA_Fn_VecCharInsert     = 0x1718F80;
inline uintptr_t RVA_Fn_WriterWriteKey    = 0x1709280;
inline uintptr_t RVA_Fn_WriterOpenBrace   = 0x1708750;
inline uintptr_t RVA_Fn_WriterCloseBrace  = 0x17087E0;
inline uintptr_t RVA_Fn_WriterWriteString = 0x1708EE0;
inline HookSpec kHookLargeFileDtor = {
    "LargeFile_Dtor", 0x1528AA0, 6, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20}
};
inline HookSpec kHookLargeFileStart = {
    "LargeFile_StartTransfer", 0x1528B60, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x6C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10}
};
inline HookSpec kHookLargeFileAccept = {
    "LargeFile_AcceptChunk", 0x1528E30, 16, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18, 0x48, 0x89, 0x50, 0x10, 0x55, 0x56, 0x57, 0x41, 0x56}
};
inline HookSpec kHookLargeFileSendNext = {
    "LargeFile_SendNextChunk", 0x15293A0, 13, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x55, 0x56, 0x57, 0x48, 0x8D, 0x6C, 0x24, 0xB0}
};
inline HookSpec kHookLargeFileUpdate = {
    "LargeFile_Update", 0x1529880, 15, 7,
    {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x48, 0x89, 0x78, 0x20}
};
inline HookSpec kHookNakamaSend = {
    "NakamaNet_Send", 0x165F8C0, 8, 8,
    {0x48, 0x83, 0xEC, 0x38, 0x83, 0x79, 0x24, 0x00}
};
inline HookSpec kHookReaderReadBlob = {
    "Reader_ReadBlob", 0x170B150, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20}
};
inline HookSpec kHookWriterWriteBlob = {
    "Writer_WriteBlob", 0x1708F80, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};

inline uintptr_t RVA_g_ModDefTable           = 0x2358080;
inline uintptr_t RVA_Vtbl_CountryModExpPred  = 0x1C56BA8;
inline uintptr_t RVA_Defines_BaseTrust       = 0x233E2A8;
inline uintptr_t RVA_Fn_DiploHasDep          = 0x4E1260;
inline HookSpec kHookBookmarkDiploExec = {
    "BookmarkDiplo_Exec", 0x4E29E0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20}
};
inline HookSpec kHookCModAdd = {
    "CModifier_Add", 0x8EA420, 15, 8,
    {0x40, 0x55, 0x41, 0x55, 0x48, 0x83, 0xEC, 0x48, 0x4C, 0x63, 0x4A, 0x64, 0x45, 0x33, 0xC0}
};
inline HookSpec kHookCModGetVal = {
    "CModifier_GetVal", 0x8E6BD0, 16, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x79, 0x10, 0x00, 0x48, 0x8B, 0xDA, 0x4C, 0x8B, 0xD9}
};
inline HookSpec kHookMt19937Next = {
    "MT19937_Next", 0x14C71B0, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x8B, 0x91, 0xC0, 0x09, 0x00, 0x00, 0x48, 0x8B, 0xD9}
};
inline HookSpec kHookIsTradeNodeDownstream = {
    "IsTradeNodeDownstream", 0xB5BD90, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18}
};
inline HookSpec kHookCtryRemoveTimedMods = {
    "Ctry_RemoveTimedMods", 0x3288B0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookUpdateTrust = {
    "Ctry_UpdateTrust", 0x2F9C50, 15, 5,
    {0x48, 0x89, 0x54, 0x24, 0x10, 0x53, 0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57}
};
inline HookSpec kHookOpinionProvOwn = {
    "Opinion_ProvListOwn", 0x4268F0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x57, 0x48, 0x8B, 0x02, 0x49, 0x8B, 0xD8, 0x48, 0x8B, 0xF9}
};
inline HookSpec kHookOpinionProvSubj = {
    "Opinion_ProvListSubj", 0x426990, 16, 7,
    {0x40, 0x56, 0x41, 0x56, 0x48, 0x8B, 0x02, 0x4D, 0x8B, 0xD1, 0x49, 0x8B, 0xF0, 0x4C, 0x8B, 0xF1}
};

inline uintptr_t RVA_Fn_GetToleranceImpl  = 0x3003B0;
inline uintptr_t RVA_Vtbl_CModInnerArr    = 0x1C37FA0;
inline uintptr_t RVA_Vtbl_CModMain        = 0x1C57288;
inline uintptr_t RVA_g_GovDlcTableStart   = 0x1FD4B20;
inline uintptr_t RVA_g_GovDlcTableEnd     = 0x1FD4E08;
inline HookSpec kHookGetToleranceOfReligion = {
    "Ctry_GetToleranceRelig", 0x2FFC60, 16, 5,
    {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55}
};
inline HookSpec kHookGovHasReformAttr = {
    "Gov_HasReformAttr", 0x7A6020, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x89, 0x54, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55}
};
inline HookSpec kHookFindStaticModifier = {
    "ModDB_FindStaticMod", 0x8843B0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x83, 0x7A, 0x18, 0x10, 0x48}
};
inline uintptr_t RVA_g_MapDatabase        = 0x233FED8;
inline HookSpec kHookSuperRegionTrig = {
    "Trig_SuperRegion", 0xC55A60, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18, 0x55}
};
inline HookSpec kHookIsInSameFederation = {
    "Ctry_IsInSameFed", 0x373DC0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41}
};

inline uintptr_t RVA_Fn_VecPushPtr        = 0x8F0E0;
inline uintptr_t RVA_Fn_OpNewArr          = 0x1A33310;
inline uintptr_t RVA_Fn_FindRegion        = 0x884450;
inline uintptr_t RVA_Vtbl_TrigRegion      = 0x1CFB110;
inline uintptr_t RVA_Vtbl_TrigProvGroup   = 0x1CFB290;
inline uintptr_t RVA_Vtbl_TrigSuperRegion = 0x1CFB410;
inline VTableHookSpec kVHookAllProvCount  = {"CAllProvCount", 0x1CFDA60, 0xC1FF90};
inline HookSpec kHookAreaTrig = {
    "Trig_Area", 0xC56920, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookRegionTrig = {
    "Trig_Region", 0xC57620, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x48, 0x89, 0x7C, 0x24, 0x20, 0x55}
};
inline HookSpec kHookProvGroupTrig = {
    "Trig_ProvGroup", 0xC57EE0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18}
};
inline HookSpec kHookCalcBaseWarScore = {
    "Prov_CalcBaseWarScore", 0xA19330, 16, 5,
    {0x44, 0x88, 0x44, 0x24, 0x18, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41}
};
inline HookSpec kHookIsWithinAdjDepth = {
    "Prov_IsWithinAdjDepth", 0xA22140, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57}
};
inline HookSpec kHookCalcAiProvWeight = {
    "Prov_CalcAiProvWeight", 0xA277F0, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x20}
};

inline uintptr_t RVA_Fn_GetRangeBase         = 0x3503D0;
inline uintptr_t RVA_Fn_RangeMinDist         = 0x3526B0;
inline uintptr_t RVA_Fn_ProvDist             = 0x2D2520;
inline uintptr_t RVA_Fn_MapLine              = 0x88A390;
inline uintptr_t RVA_Fn_RangeBonus           = 0x3F14A0;
inline uintptr_t RVA_Fn_RelatedBonus         = 0x7ACEC0;
inline uintptr_t RVA_Fn_PortRange            = 0x350A20;
inline uintptr_t RVA_g_RangeBonusVal         = 0x233E0BC;

inline HookSpec kHookIsProvInRange = {
    "Ctry_IsProvInRange", 0x3520D0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x48, 0x83, 0xEC, 0x30}
};
inline HookSpec kHookUpdatePortTable = {
    "Ctry_UpdatePortTable", 0x350B80, 18, 5,
    {0x4C, 0x8B, 0xDC, 0x53, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00}
};
inline HookSpec kHookAiArmySearch = {
    "AI_ArmySearch", 0x1022B0, 14, 5,
    {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline HookSpec kHookUnitPathSearch = {
    "Unit_PathSearch", 0x96C520, 15, 5,
    {0x4C, 0x89, 0x4C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x48, 0x89, 0x4C, 0x24, 0x08}
};
inline HookSpec kHookUnitNeighbourMoves = {
    "Unit_NeighbourMoves", 0x195750, 14, 5,
    {0x44, 0x88, 0x4C, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x10, 0x55, 0x53, 0x41, 0x54}
};
inline HookSpec kHookArmyHasMod = {
    "CArmy_HasModifier", 0xD40AE0, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x4C, 0x89, 0x4C, 0x24, 0x20}
};
inline HookSpec kHookArmyGetModVal = {
    "CArmy_GetModifierVal", 0xD40790, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x44, 0x88, 0x4C, 0x24, 0x20, 0x55, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookRoughTravel = {
    "Unit_RoughTravel", 0x96C400, 15, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x8B, 0x05, 0xCC, 0x3A, 0x9D, 0x01, 0x48, 0x8B, 0xD9}
};
inline HookSpec kHookEtsTableLookup = {
    "Tbb_EtsTableLookup", 0xDF320, 15, 6,
    {0x40, 0x53, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x30, 0x4C, 0x8B, 0xF1}
};
inline HookSpec kHookCtryGetCachedMods = {
    "Ctry_GetCachedMods", 0x93D750, 16, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x7C, 0x24, 0x18, 0x55, 0x48, 0x8D, 0x6C, 0x24, 0xB0}
};
inline HookSpec kHookProvAddTempMod = {
    "Prov_AddTempMod", 0x9F9DE0, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x57, 0x41, 0x54}
};
inline HookSpec kHookProvReadMember = {
    "Prov_ReadMember", 0x9D8FC0, 14, 5,
    {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56}
};
inline HookSpec kHookChecksumTaskInvoke = {
    "Startup_ChecksumInvoke", 0x2178D0, 18, 6,
    {0x40, 0x53, 0x48, 0x83, 0xEC, 0x60, 0x48, 0x8B, 0xD9, 0x48, 0xC7, 0x44, 0x24, 0x40, 0x00, 0x00, 0x00, 0x00}
};
inline HookSpec kHookDatabaseLoad = {
    "Startup_DatabaseLoad", 0x208620, 17, 6,
    {0x40, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0xB8, 0xF0, 0xF5, 0x00, 0x00}
};
inline HookSpec kHookMenuChecksumPoll = {
    "Startup_MenuChecksumPoll", 0x211100, 16, 6,
    {0x40, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x81, 0x30, 0x04, 0x00, 0x00, 0x48, 0x8B, 0xF9}
};

// (AI_FM) 0-RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline HookSpec  kHookCalcLibertyDesire = {"Ctry_CalcLibertyDesire", 0, 0, 0, {}};
inline HookSpec  kHookAiFmAddAction     = {"AiFm_AddOrUpdAction",    0, 0, 0, {}};
inline HookSpec  kHookWarCalcWarScore   = {"CWar_CalcWarScore",      0, 0, 0, {}};
inline HookSpec  kHookCalcStrMaxFL      = {"Ctry_CalcStrMaxFL",      0, 0, 0, {}};
inline HookSpec  kHookIsProvInCoreRange = {"Ctry_IsProvInCoreRange", 0, 0, 0, {}};
inline uintptr_t RVA_Fn_AiFmIsOngoing   = 0;
inline uintptr_t RVA_g_AiFmMinActScore  = 0;

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline uintptr_t      RVA_Vtbl_TrigAbsolutism = 0;
inline uintptr_t      RVA_Vtbl_TrigLightShip  = 0;
inline uintptr_t      RVA_Vtbl_TrigHeavyShip  = 0;
inline uintptr_t      RVA_Vtbl_SetCtryFlagEff = 0;
inline uintptr_t      RVA_Vtbl_ClrCtryFlagEff = 0;
inline VTableHookSpec kVHookSetCtryFlagEff    = {"SetCtryFlagEff", 0, 0};
inline VTableHookSpec kVHookClrCtryFlagEff    = {"ClrCtryFlagEff", 0, 0};

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline uintptr_t RVA_Vtbl_TrigFormerColonial = 0;
inline uintptr_t RVA_Vtbl_TrigIsIsland       = 0;
inline uintptr_t RVA_Vtbl_TrigNumOfLoans     = 0;
inline uintptr_t RVA_Vtbl_TrigGovRank        = 0;
inline uintptr_t RVA_Vtbl_TrigNormalHist     = 0;
inline uintptr_t RVA_Vtbl_TrigIsReligEnabled = 0;
inline uintptr_t RVA_Vtbl_TrigUsesDoom       = 0;
inline uintptr_t RVA_Fn_CtryUsesDoom         = 0;
inline uintptr_t RVA_g_EstateDb              = 0;

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline uintptr_t RVA_Vtbl_TrigSameTradeNode   = 0;
inline uintptr_t RVA_Vtbl_TrigHasOwnerAccCult = 0;
inline uintptr_t RVA_Vtbl_TrigIsPartOfHRE     = 0;

// Wave J+ 0-RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline uintptr_t RVA_Vtbl_TrigOwnerCulture    = 0;
inline uintptr_t RVA_Vtbl_TrigIsRevolutionary = 0;

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline HookSpec  kHookGetMonthlyPowerUpkeep   = {"Ctry_GetMonthlyPowerUpkeep", 0, 0, 0, {}};
inline uintptr_t RVA_Fn_PowerUpkeepBase       = 0;
inline uintptr_t RVA_Fn_GetMaxFreeDipLeaders  = 0;
inline uintptr_t RVA_Fn_CModHasMod            = 0;
inline uintptr_t RVA_g_LeaderUpkeepCost       = 0;

inline HookSpec  kHookUpdateTotalDev          = {"Ctry_UpdateTotalDev",        0, 0, 0, {}};
inline uintptr_t RVA_Fn_UpdTotDev_Check       = 0;
inline uintptr_t RVA_Fn_CalcTotalDev          = 0;
inline uintptr_t RVA_g_DevCapVal              = 0;
inline uintptr_t RVA_Fn_UpdTotDev_E2C         = 0;
inline uintptr_t RVA_Fn_UpdTotDev_E34         = 0;
inline uintptr_t RVA_g_E34Min                 = 0;
inline uintptr_t RVA_g_E34Max                 = 0;
inline HookSpec  kHookRkDevMod93F2A0          = {"Ctry_RkDevMod93F2A0",        0, 0, 0, {}};

inline HookSpec  kHookUpdatePowerProjection   = {"Ctry_UpdatePowerProjection", 0, 0, 0, {}};
inline uintptr_t RVA_Vtbl_TrigNonSovSubjHolds = 0;

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline HookSpec  kHookCountryCheckRandomEvents = {"Ctry_CheckRandomEvents",    0, 0, 0, {}};
inline uintptr_t RVA_Fn_DateGetDayOfYear       = 0;
inline HookSpec  kHookCtryAddModList1F0        = {"Ctry_AddModList1F0",        0, 0, 0, {}};
inline uintptr_t RVA_Vtbl_TrigIsHomeOwnerArea  = 0;
inline uintptr_t RVA_Vtbl_TrigIsCore           = 0;
inline uintptr_t RVA_Vtbl_TrigDevelopment      = 0;
inline uintptr_t RVA_Vtbl_TrigHasOpinion       = 0;
inline uintptr_t RVA_Fn_TokenToStr             = 0;
inline HookSpec  kHookUpdateCoalitionTargets   = {"Ctry_UpdateCoalitionTgts",  0, 0, 0, {}};
inline uintptr_t RVA_Fn_CoalitionFallback      = 0;
inline uintptr_t RVA_Fn_CoalitionPushPtr       = 0;
inline HookSpec  kHookCalcDiploRelSlots        = {"Ctry_CalcDiploRelSlots",    0, 0, 0, {}};
inline uintptr_t RVA_Fn_CountsTowardsRelLimit  = 0;
inline HookSpec  kHookUpdateActiveCountries    = {"GS_UpdateActiveCountries",  0, 0, 0, {}};
inline HookSpec  kHookAiBuildBuildings         = {"Ai_BuildBuildings",         0, 0, 0, {}};
inline HookSpec  kHookCountProvBuildings       = {"Prov_CountBuildings",       0, 0, 0, {}};
inline uintptr_t RVA_Fn_CListPushTag           = 0;
inline HookSpec  kHookProvCalcS26              = {"Prov_CalcS26",              0, 0, 0, {}};
inline HookSpec  kHookProvCalcS33              = {"Prov_CalcS33",              0, 0, 0, {}};
inline uintptr_t RVA_Fn_S33_A07320             = 0;

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline HookSpec       kHookSetArmyTradition       = {"Ctry_SetArmyTradition",   0, 0, 0, {}};
inline HookSpec       kHookSetNavyTradition       = {"Ctry_SetNavyTradition",   0, 0, 0, {}};
inline uintptr_t      RVA_CtryDailyUpd_FlushSite  = 0; // cmp byte ptr [r14+0x2885], 0 (8B)
inline uintptr_t      RVA_CtryDailyUpd_FlushRes   = 0; // +8
inline uintptr_t      RVA_CtryDailyUpd_ReasonStr  = 0; // "country.cpp:9210"
inline uintptr_t      RVA_Fn_CtryCachedDataUpd    = 0; // CCountryCachedData::Update
inline uint32_t       OFF_Ctry_RKDirty            = 0; // 0x2882
inline uint32_t       OFF_Ctry_RKReason           = 0; // 0x2858
inline uint32_t       OFF_Ctry_CachedData         = 0; // 0x23C8
inline uint32_t       OFF_StaticMods_ArmyTrad     = 0; // 0x8D0
inline uint32_t       OFF_StaticMods_NavyTrad     = 0; // 0x8E0

inline uintptr_t      RVA_RK_BorderDivStart       = 0; // 0x942222
inline uintptr_t      RVA_RK_BorderDivExit        = 0; // 0x942273
inline uintptr_t      RVA_RK_Zero1C38Start        = 0; // 0x94030B
inline uintptr_t      RVA_RK_Zero1C38Exit         = 0; // 0x94038E
inline uintptr_t      RVA_RK_Zero2060Start        = 0; // 0x9404DA
inline uintptr_t      RVA_RK_Zero2060Exit         = 0; // 0x94056E
inline HookSpec       kHookAddBorderProv          = {"Ctry_AddBorderProv",      0, 0, 0, {}};

inline uintptr_t      RVA_Fn_EffResolveEventTgt   = 0; // 0x5EDC90
inline uintptr_t      RVA_g_EventTgtNames         = 0; // 0x2357D80
inline uintptr_t      RVA_g_EventTgtEmptyStr      = 0; // 0x1FD3278

inline uintptr_t      RVA_Vtbl_SaveEventTgtEff    = 0; // 0x1C9BF68
inline uintptr_t      RVA_Fn_SaveEventTgtScope    = 0; // 0x6FAA30

inline uintptr_t      RVA_Vtbl_RemBuildingEff     = 0; // 0x1C97DA8
inline VTableHookSpec kVHookRemBuildingEff        = {"RemBuildingEff",          0, 0};
inline HookSpec       kHookRelHasAlliance         = {"CRel_HasAlliance",        0, 0, 0, {}};
inline HookSpec       kHookDiploMonAgreements     = {"CDiplo_MonAgreements",    0, 0, 0, {}};
inline uintptr_t      RVA_Fn_TrigIsPartOfHRE      = 0; // 0xC67420
inline uintptr_t      RVA_Fn_TrigCulture          = 0; // 0xC09500
inline HookSpec       kHookGovAttr7B1A80          = {"CGov_HasAttr7B1A80",      0, 0, 0, {}};

// RVA dynamic symbols (resolved at runtime via ResolveWaveEAndGExtras — zero hardcoded RVAs).
inline VTableHookSpec kVHookSelectEventOpt        = {"SelectEventOpt_Exec",     0, 0};
inline uintptr_t      RVA_Str_EvOptRKReason       = 0;
inline uintptr_t      RVA_Fn_ResolveEventHandle   = 0;
inline uintptr_t      RVA_Vtbl_TrigIsNeighborOf   = 0;
inline uintptr_t      RVA_Vtbl_TrigDynasty        = 0;
inline VTableHookSpec kVHookTrigDynasty           = {"Trig_Dynasty",            0, 0};
inline uintptr_t      RVA_Fn_RulerHasDynasty      = 0;
inline HookSpec       kHookGetValidCasusBellis    = {"Diplo_GetValidCBs",       0, 0, 0, {}};
inline uintptr_t      RVA_Fn_GetDatabase1F9210    = 0;
inline uintptr_t      RVA_Fn_VecPushTagDFDE0      = 0;
inline HookSpec       kHookRebelShortCircuit      = {"Rebel_ShortCircuit",      0, 0, 0, {}};
inline uintptr_t      RVA_Fn_CalcTotalUnrest      = 0;
inline uintptr_t      RVA_Fn_RebelAddA85650       = 0;
inline HookSpec       kHookHreEmperorAccess       = {"HRE_EmperorAccess",       0, 0, 0, {}};
inline HookSpec       kHookHasMilAccessOverlord   = {"Ctry_HasMilAccOv",        0, 0, 0, {}};
inline HookSpec       kHookCalcUnitTypeStrength   = {"Reg_CalcUnitTypeStr",     0, 0, 0, {}};
inline HookSpec       kHookGetLastCoreActivity    = {"Prov_GetLastCoreAct",     0, 0, 0, {}};
inline HookSpec       kHookProvCalcS27            = {"Prov_CalcS27_B44F50",     0, 0, 0, {}};
inline HookSpec       kHookBorderStampRebuild     = {"BorderStamp_Rebuild",     0, 0, 0, {}};
inline HookSpec       kHookCalcAggressiveExp      = {"Ctry_CalcAE",             0, 0, 0, {}};
inline uintptr_t      RVA_g_AeCacheEts            = 0;

#include "eu4_rvas_gog.inl"

enum class Storefront : uint8_t {
    Unknown              = 0,
    Steam_13750          = 1,
    Gog_13752            = 2,
    DynamicResolved      = 3,
    Steam_13750_Extended = 4,
    Gog_13752_Extended   = 5
};
inline Storefront g_active_storefront = Storefront::Unknown;

inline const char* StorefrontName(Storefront sf) {
    switch (sf) {
        case Storefront::Steam_13750:          return "Steam 1.37.5.0";
        case Storefront::Gog_13752:            return "GOG 1.37.5.2 (86512)";
        case Storefront::DynamicResolved:      return "Dynamic (Auto-Resolved)";
        case Storefront::Steam_13750_Extended: return "Steam 1.37.5.0 (Extended PE)";
        case Storefront::Gog_13752_Extended:   return "GOG 1.37.5.2 (Extended PE)";
        default:                               return "Unknown";
    }
}

inline void ApplyStaticStorefrontTable(Storefront base_sf) {
    static Storefront s_applied = Storefront::Steam_13750;
    if (base_sf == Storefront::Steam_13750) {
        if (s_applied != Storefront::Steam_13750) {
            ApplySteam13750Rvas();
            s_applied = Storefront::Steam_13750;
        }
    } else if (base_sf == Storefront::Gog_13752) {
        if (s_applied != Storefront::Gog_13752) {
            ApplyGog13752Rvas();
            s_applied = Storefront::Gog_13752;
        }
    }
}

inline Storefront InitRvaTableForPe(uint32_t size_of_image, uint32_t timestamp) {
    if (size_of_image == 0x25E0000u && timestamp == 0x66FE6AB9u) {
        ApplyStaticStorefrontTable(Storefront::Steam_13750);
        g_active_storefront = Storefront::Steam_13750;
        return g_active_storefront;
    }
    if (size_of_image == 0x25C3000u && timestamp == 0x6915E11Fu) {
        ApplyStaticStorefrontTable(Storefront::Gog_13752);
        g_active_storefront = Storefront::Gog_13752;
        return g_active_storefront;
    }
    g_active_storefront = Storefront::Unknown;
    return g_active_storefront;
}

inline Storefront InitRvaTableForExtendedPe(uint32_t size_of_image,
                                            uint32_t timestamp,
                                            uint32_t text_va,
                                            uint32_t text_vsize,
                                            uint32_t rdata_va,
                                            uint32_t rdata_vsize,
                                            uint32_t data_va) {
    const Storefront exact = InitRvaTableForPe(size_of_image, timestamp);
    if (exact != Storefront::Unknown) return exact;

    if (timestamp == 0x66FE6AB9u && size_of_image > 0x25E0000u && size_of_image <= 0x10000000u &&
        text_va == 0x00001000u && text_vsize == 0x01B64D78u &&
        rdata_va == 0x01B66000u && rdata_vsize == 0x0044999Au &&
        data_va == 0x01FB0000u) {
        ApplyStaticStorefrontTable(Storefront::Steam_13750);
        g_active_storefront = Storefront::Steam_13750_Extended;
        return g_active_storefront;
    }
    if (timestamp == 0x6915E11Fu && size_of_image > 0x25C3000u && size_of_image <= 0x10000000u &&
        text_va == 0x00001000u && rdata_va != 0u && data_va != 0u) {
        ApplyStaticStorefrontTable(Storefront::Gog_13752);
        g_active_storefront = Storefront::Gog_13752_Extended;
        return g_active_storefront;
    }
    g_active_storefront = Storefront::Unknown;
    return g_active_storefront;
}

inline DecodedDate DecodeEu4Date(int32_t raw) {
    static constexpr int kMonthDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int64_t h = static_cast<int64_t>(raw) - 43800000LL;
    int64_t days = (h >= 0) ? (h / 24) : ((h - 23) / 24);
    int64_t y = (days >= 0) ? (days / 365) : ((days - 364) / 365);
    int doy = static_cast<int>(days - y * 365);
    int m = 0;
    while (m < 11 && doy >= kMonthDays[m]) {
        doy -= kMonthDays[m];
        ++m;
    }
    return {static_cast<int>(y), m + 1, doy + 1};
}

}
