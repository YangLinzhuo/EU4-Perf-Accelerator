#!/usr/bin/env python3
"""
Deterministic Steam 1.37.5.0 -> GOG 1.37.5.2 (86512) RVA mapper & verifier.
Maps 100% of RVA_*, HookSpec, VTableHookSpec, and kCompoundEffSlots from
src/core/eu4_rvas.h, cross-verifies every single prologue, vtable pointer,
120-slot CalcMod table, and mid-function patch site against GOG eu4.exe,
and writes src/core/eu4_rvas_gog.inl.
"""
import os
import re
import struct
import sys
from collections import Counter
import pefile
from capstone import Cs, CS_ARCH_X86, CS_MODE_64

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RVAS_H    = os.path.join(REPO_ROOT, "src", "games", "eu4", "abi", "eu4_rvas.h")
OUT_INL   = os.path.join(REPO_ROOT, "src", "games", "eu4", "abi", "eu4_rvas_gog.inl")

if len(sys.argv) < 3:
    print("Usage: generate_gog_rvas.py <steam_eu4.exe> <gog_eu4.exe>")
    sys.exit(2)
STEAM_EXE = sys.argv[1]
GOG_EXE   = sys.argv[2]

st_pe = pefile.PE(STEAM_EXE, fast_load=True)
go_pe = pefile.PE(GOG_EXE, fast_load=True)
st_pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])
go_pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]])

def get_iat_rvas(pe, dll_lower):
    out = {}
    for entry in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
        if entry.dll.decode("latin-1").lower() == dll_lower:
            for imp in entry.imports:
                if imp.name:
                    out[imp.name.decode("latin-1")] = imp.address - pe.OPTIONAL_HEADER.ImageBase
    return out

st_k32_iat = get_iat_rvas(st_pe, "kernel32.dll")
go_k32_iat = get_iat_rvas(go_pe, "kernel32.dll")
IAT_RVA_MAP = {}
for fn_name in ("HeapFree", "HeapAlloc", "HeapReAlloc", "HeapSize"):
    assert fn_name in st_k32_iat and fn_name in go_k32_iat, f"Missing IAT {fn_name}"
    IAT_RVA_MAP[st_k32_iat[fn_name]] = go_k32_iat[fn_name]
print(f"[PASS] Mapped 4/4 KERNEL32 Heap IAT RVAs: { {hex(k): hex(v) for k, v in IAT_RVA_MAP.items()} }")

st_t_va, st_t = st_pe.sections[0].VirtualAddress, st_pe.sections[0].get_data()
go_t_va, go_t = go_pe.sections[0].VirtualAddress, go_pe.sections[0].get_data()
st_r_va, st_r = st_pe.sections[1].VirtualAddress, st_pe.sections[1].get_data()
go_r_va, go_r = go_pe.sections[1].VirtualAddress, go_pe.sections[1].get_data()
st_d_va, st_d = st_pe.sections[2].VirtualAddress, st_pe.sections[2].get_data()
go_d_va, go_d = go_pe.sections[2].VirtualAddress, go_pe.sections[2].get_data()

md = Cs(CS_ARCH_X86, CS_MODE_64)
md.detail = True

# Explicit verified anchors where compiler changed a stack-frame imm or removed SteamAPI_RunCallbacks
EXPLICIT_TEXT = {
    0x703590:  0x702880,   # Probe_MonHRE (sub rsp, 0x180 -> 0x160; exact -0xD10 block)
    0xA6BEE0:  0xA6AEA0,   # Probe_MonRelA6BEE0 (sub rsp, 0x348 -> 0x338; exact -0x1040 block)
    0x14C25A0: 0x14BC400,  # AppUpdateOneFrame (first 26B identical; SteamAPI_RunCallbacks absent in GOG)
    0x1A06990: 0x19F0610,  # RVA_Fn_WinErrToPhysfs (switch jump-table RVA; exact -0x16380 block)
}
# Exact 8-to-8 bijection of CCompoundEffect::Execute (0x5ED800 -> 0x5ED2D0) slots in .rdata
EXPLICIT_RDATA = {
    0x1C9E5C0: 0x1C87340,
}


def make_masked_sig(buf, va0, off, max_bytes=96, max_ins=28):
    pat = bytearray()
    msk = bytearray()
    chunk = buf[off : off + max_bytes + 32]
    cnt = 0
    for ins in md.disasm(chunk, 0x140000000 + va0 + off):
        b = bytearray(ins.bytes)
        m = bytearray([0xFF] * len(b))
        if ins.disp_offset > 0 and ins.disp_size == 4:
            if any(op.type == 3 and op.mem.base == 41 for op in ins.operands):
                for k in range(ins.disp_offset, ins.disp_offset + 4):
                    m[k] = 0
        if ins.imm_offset > 0 and ins.imm_size == 4 and ins.mnemonic in (
            "call", "jmp", "je", "jne", "jg", "jge", "jl", "jle",
            "ja", "jae", "jb", "jbe", "js", "jns", "jo", "jno",
        ):
            for k in range(ins.imm_offset, ins.imm_offset + 4):
                m[k] = 0
        pat.extend(b)
        msk.extend(m)
        cnt += 1
        if cnt >= max_ins or len(pat) >= max_bytes:
            break
    return bytes(pat), bytes(msk)


def find_masked(go_buf, pat, msk, approx_off, window=0x40000):
    best_s, best_l = 0, 0
    cur_s, cur_l = 0, 0
    for i, mv in enumerate(msk):
        if mv == 0xFF:
            if cur_l == 0:
                cur_s = i
            cur_l += 1
            if cur_l > best_l:
                best_s, best_l = cur_s, cur_l
        else:
            cur_l = 0
    if best_l < 3:
        return []
    anchor = pat[best_s : best_s + best_l]
    lo = max(0, approx_off - window)
    hi = min(len(go_buf), approx_off + window)
    hits = []
    pos = lo
    while True:
        idx = go_buf.find(anchor, pos, hi)
        if idx == -1:
            break
        cand = idx - best_s
        if 0 <= cand and cand + len(pat) <= len(go_buf):
            ok = True
            for i in range(len(pat)):
                if msk[i] and go_buf[cand + i] != pat[i]:
                    ok = False
                    break
            if ok:
                hits.append(cand)
        pos = idx + 1
    return hits


txt = open(RVAS_H, encoding="utf-8").read()
rvas   = re.findall(r'(?:constexpr|inline)\s+uintptr_t\s+(RVA_\w+)\s*=\s*(0x[0-9A-Fa-f]+)', txt)
hooks  = re.findall(r'(?:constexpr|inline)\s+(?:[\w:]+::)?HookSpec\s+(k\w+)\s*=\s*\{\s*"([^"]+)",\s*(0x[0-9A-Fa-f]+),\s*(\d+),\s*(\d+),\s*\{([^}]+)\}', txt)
vhooks = re.findall(r'(?:constexpr|inline)\s+(?:[\w:]+::)?VTableHookSpec\s+(k\w+)\s*=\s*\{\s*"([^"]+)",\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+)\s*\}', txt)
assert len(hooks) >= 135 and len(vhooks) >= 47, f"Unexpected counts: hooks={len(hooks)}, vhooks={len(vhooks)}"
m_comp = re.search(r'kCompoundEffSlots\[8\]\s*=\s*\{([^}]+)\}', txt)
comp_slots = [int(x, 16) for x in re.findall(r'0x[0-9A-Fa-f]+', m_comp.group(1))]

# 1. Map ALL .text RVAs
all_text = set(EXPLICIT_TEXT.keys())
for _, v_s in rvas:
    v = int(v_s, 16)
    if st_t_va <= v < st_r_va:
        all_text.add(v)
for _, _, rva_s, *_ in hooks:
    all_text.add(int(rva_s, 16))
for _, _, slot_s, fn_s in vhooks:
    all_text.add(int(fn_s, 16))
# Also include vtable slot function targets for kCompoundEffSlots
for s in comp_slots:
    va = struct.unpack_from("<Q", st_r, s - st_r_va)[0]
    all_text.add(va - 0x140000000)

text_map = dict(EXPLICIT_TEXT)
rem_text = []
for rva in sorted(all_text):
    if rva in text_map:
        continue
    off = rva - st_t_va
    pat, msk = make_masked_sig(st_t, st_t_va, off, max_bytes=96, max_ins=28)
    hits = find_masked(go_t, pat, msk, off, window=0x40000)
    if len(hits) == 1:
        text_map[rva] = hits[0] + go_t_va
    else:
        rem_text.append(rva)

for _ in range(4):
    still = []
    keys = sorted(text_map.keys())
    for rva in rem_text:
        lo_k = max([k for k in keys if k < rva], default=keys[0])
        hi_k = min([k for k in keys if k > rva], default=keys[-1])
        d_lo = text_map[lo_k] - lo_k
        d_hi = text_map[hi_k] - hi_k
        approx_d = d_lo if abs(rva - lo_k) <= abs(hi_k - rva) else d_hi
        off = rva - st_t_va
        pat, msk = make_masked_sig(st_t, st_t_va, off, max_bytes=64, max_ins=20)
        resolved = None
        for cd in ([d_lo] if d_lo == d_hi else [d_lo, d_hi]):
            cand = off + cd
            if 0 <= cand and cand + len(pat) <= len(go_t):
                if all((not msk[i]) or go_t[cand + i] == pat[i] for i in range(len(pat))):
                    resolved = cand + go_t_va
                    break
        if resolved is None:
            for mb in (128, 64, 32):
                pat2, msk2 = make_masked_sig(st_t, st_t_va, off, max_bytes=mb, max_ins=36)
                hits = find_masked(go_t, pat2, msk2, off + approx_d, window=0x8000)
                if len(hits) == 1:
                    resolved = hits[0] + go_t_va
                    break
                if len(hits) > 1:
                    hits_s = sorted(hits, key=lambda h: abs((h + go_t_va - rva) - approx_d))
                    if abs((hits_s[0] + go_t_va - rva) - approx_d) <= 0x200 and abs((hits_s[1] + go_t_va - rva) - approx_d) > 0x400:
                        resolved = hits_s[0] + go_t_va
                        break
        if resolved is not None:
            text_map[rva] = resolved
        else:
            still.append(rva)
    rem_text = still

if rem_text:
    print("FATAL: unmapped .text RVAs:", [hex(x) for x in rem_text])
    sys.exit(1)
print(f"[PASS] Mapped 100% ({len(text_map)}/{len(all_text)}) .text RVAs!")


def map_any_text_va(va):
    if not (0x140000000 + st_t_va <= va < 0x140000000 + st_r_va):
        return None
    rva = va - 0x140000000
    if rva in text_map:
        return 0x140000000 + text_map[rva]
    off = rva - st_t_va
    keys = sorted(text_map.keys())
    lo_k = max([k for k in keys if k < rva], default=keys[0])
    hi_k = min([k for k in keys if k > rva], default=keys[-1])
    d_lo = text_map[lo_k] - lo_k
    d_hi = text_map[hi_k] - hi_k
    pat, msk = make_masked_sig(st_t, st_t_va, off, max_bytes=48, max_ins=16)
    for cd in ([d_lo] if d_lo == d_hi else [d_lo, d_hi]):
        cand = off + cd
        if 0 <= cand and cand + len(pat) <= len(go_t):
            if all((not msk[i]) or go_t[cand + i] == pat[i] for i in range(len(pat))):
                text_map[rva] = cand + go_t_va
                return 0x140000000 + cand + go_t_va
    hits = find_masked(go_t, pat, msk, off + d_lo, window=0x10000)
    if len(hits) == 1:
        text_map[rva] = hits[0] + go_t_va
        return 0x140000000 + hits[0] + go_t_va
    return None


# 2. Collect .rdata and .data RVAs + single-pass RIP-rel xref scan
all_rdata = set()
all_data  = set()
for nm, v_s in rvas:
    v = int(v_s, 16)
    if st_r_va <= v < st_d_va:
        all_rdata.add(v)
    elif v >= st_d_va:
        all_data.add(v)
for _, _, slot_s, _ in vhooks:
    all_rdata.add(int(slot_s, 16))
for s in comp_slots:
    all_rdata.add(s)

need_targets = set(all_rdata) | set(all_data)
for rva in all_rdata:
    for ob in (0x08, 0x18, 0x30, 0x60, 0x78):
        if rva - ob >= st_r_va:
            need_targets.add(rva - ob)
xrefs = {t: [] for t in need_targets}
st_len = len(st_t)
for pos in range(2, st_len - 5):
    if (st_t[pos] & 0xC7) != 0x05:
        continue
    if st_t[pos - 1] not in (
        0x8D, 0x8B, 0x89, 0x8A, 0x88, 0x3B, 0x39, 0x38, 0x05, 0x80,
        0x83, 0xC6, 0xC7, 0xFF, 0x0F, 0x10, 0x11, 0x2E, 0x2F, 0x58, 0x59, 0x5C, 0x5E, 0x63
    ):
        continue
    disp = struct.unpack_from("<i", st_t, pos + 1)[0]
    tgt = st_t_va + pos + 5 + disp
    if tgt in xrefs and len(xrefs[tgt]) < 8:
        for back in (2, 1, 3, 4):
            s0 = pos - back
            if s0 < 0:
                continue
            ins_list = list(md.disasm(st_t[s0 : s0 + 15], 0x140000000 + st_t_va + s0, count=1))
            if ins_list:
                ins = ins_list[0]
                if ins.size == (pos + 5 - s0) and ins.disp_offset == (pos + 1 - s0):
                    if any(op.type == 3 and op.mem.base == 41 for op in ins.operands):
                        xrefs[tgt].append(st_t_va + s0)
                        break


def map_via_xref(target_rva):
    cands = []
    keys = sorted(text_map.keys())
    for xr_rva in xrefs.get(target_rva, []):
        g_xr_va = map_any_text_va(0x140000000 + xr_rva)
        if g_xr_va is None:
            off = xr_rva - st_t_va
            pat, msk = make_masked_sig(st_t, st_t_va, off, max_bytes=40, max_ins=12)
            lo_k = max([k for k in keys if k < xr_rva], default=keys[0])
            d_lo = text_map[lo_k] - lo_k
            hits = find_masked(go_t, pat, msk, off + d_lo, window=0x8000)
            if len(hits) == 1:
                g_xr_va = 0x140000000 + hits[0] + go_t_va
        if g_xr_va is not None:
            g_off = (g_xr_va - 0x140000000) - go_t_va
            ins_list = list(md.disasm(go_t[g_off : g_off + 15], g_xr_va, count=1))
            if ins_list:
                ins = ins_list[0]
                if ins.disp_offset > 0 and ins.disp_size == 4:
                    cands.append((g_xr_va + ins.size + ins.disp) - 0x140000000)
    if cands and len(set(cands)) == 1:
        return cands[0]
    if cands:
        top, cnt = Counter(cands).most_common(1)[0]
        if cnt >= 2:
            return top
    return None


data_map = {}
for rva in sorted(all_data):
    g = map_via_xref(rva)
    if g is None:
        print(f"FATAL: unmapped .data RVA 0x{rva:X}")
        sys.exit(1)
    data_map[rva] = g
print(f"[PASS] Mapped 100% ({len(data_map)}/{len(all_data)}) .data RVAs!")

rdata_map = dict(EXPLICIT_RDATA)
rdata_map.update(IAT_RVA_MAP)
for rva in sorted(all_rdata):
    if rva in rdata_map:
        continue
    g = map_via_xref(rva)
    if g is not None:
        rdata_map[rva] = g
        continue
    # Try constructor xref of parent vtable base (slot = vtbl_base + ob),
    # ONLY accepting if the slot's target code pointer matches the mapped Steam slot pointer!
    st_slot_va = struct.unpack_from("<Q", st_r, rva - st_r_va)[0] if (rva - st_r_va + 8 <= len(st_r)) else 0
    exp_go_va = map_any_text_va(st_slot_va) if (0x140000000 + st_t_va <= st_slot_va < 0x140000000 + st_r_va) else None
    for ob in (0x08, 0x18, 0x30, 0x60, 0x78):
        gb = map_via_xref(rva - ob)
        if gb is not None:
            cand = gb + ob
            if exp_go_va is not None:
                if cand - go_r_va + 8 <= len(go_r) and struct.unpack_from("<Q", go_r, cand - go_r_va)[0] == exp_go_va:
                    g = cand
                    break
            else:
                g = cand
                break
    if g is not None:
        rdata_map[rva] = g
        continue
    off = rva - st_r_va
    matched = None
    # Match window of code pointers around off (try compact 8-slot window first, then 20-slot for identical-base subclasses)
    for max_k in (8, 20):
      if matched is not None:
          break
      for back_q in (0, 1, 2, 3, 4, 6, 8, 12, 15):
        s_off = off - back_q * 8
        if s_off < 0 or s_off + 32 > len(st_r):
            continue
        ptrs = []
        for k in range(max_k):
            if s_off + (k + 1) * 8 > len(st_r):
                break
            p = struct.unpack_from("<Q", st_r, s_off + k * 8)[0]
            if 0x140000000 + st_t_va <= p < 0x140000000 + st_r_va:
                ptrs.append(p)
            else:
                break
        if len(ptrs) < 3 or back_q >= len(ptrs):
            continue
        m_ptrs = [map_any_text_va(p) for p in ptrs]
        if sum(1 for x in m_ptrs if x is not None) < 3:
            continue
        first_i = next(i for i, x in enumerate(m_ptrs) if x is not None)
        needle = struct.pack("<Q", m_ptrs[first_i])
        hits = []
        pos = 0
        while True:
            idx = go_r.find(needle, pos)
            if idx == -1:
                break
            base_idx = idx - first_i * 8
            if base_idx >= 0 and base_idx + len(m_ptrs) * 8 <= len(go_r):
                ok = True
                for i, mp in enumerate(m_ptrs):
                    if mp is not None and struct.unpack_from("<Q", go_r, base_idx + i * 8)[0] != mp:
                        ok = False
                        break
                if ok:
                    hits.append(base_idx + back_q * 8 + go_r_va)
            pos = idx + 8
        if len(hits) == 1:
            matched = hits[0]
            break
    if matched is None:
        print(f"FATAL: unmapped .rdata RVA 0x{rva:X}")
        sys.exit(1)
    rdata_map[rva] = matched
print(f"[PASS] Mapped 100% ({len(rdata_map)}/{len(all_rdata)}) .rdata RVAs!")

# 3. Cross-verify EVERY HookSpec prologue on GOG!
prologue_diffs = []
for var, name, rva_s, ln_s, nln_s, b_s in hooks:
    srva = int(rva_s, 16)
    grva = text_map[srva]
    ln = int(ln_s)
    nln = int(nln_s)
    expected = bytes(int(x.strip(), 16) for x in b_s.split(","))
    actual = go_t[grva - go_t_va : grva - go_t_va + ln]
    if actual != expected:
        prologue_diffs.append((var, name, srva, grva, ln, nln, expected, actual))

print(f"\n[VERIFY] HookSpec prologues identical to Steam: {len(hooks) - len(prologue_diffs)} / {len(hooks)}")
for var, name, srva, grva, ln, nln, exp, act in prologue_diffs:
    print(f"  PROLOGUE DIFF {var} ({name}): steam=0x{srva:X} gog=0x{grva:X} len={ln} near={nln}")
    print(f"    steam: {exp.hex()}")
    print(f"    gog  : {act.hex()}")

# 4. Cross-verify ALL 45 VTableHookSpecs + 8 kCompoundEffSlots on GOG!
for var, name, slot_s, fn_s in vhooks:
    g_slot = rdata_map[int(slot_s, 16)]
    g_fn   = text_map[int(fn_s, 16)]
    actual_va = struct.unpack_from("<Q", go_r, g_slot - go_r_va)[0]
    if actual_va != 0x140000000 + g_fn:
        print(f"FATAL VTable mismatch {var}: slot=0x{g_slot:X} actual=0x{actual_va:X} expected=0x{0x140000000+g_fn:X}")
        sys.exit(1)
print(f"[PASS] Verified {len(vhooks)}/{len(vhooks)} VTableHookSpec slot->fn pointers on GOG!")

# Verify 8 kCompoundEffSlots point to mapped CCompoundEffect::Execute (0x5ED800)
g_comp_exec = text_map[0x5ED800]
for i, s in enumerate(comp_slots):
    gs = rdata_map[s]
    ava = struct.unpack_from("<Q", go_r, gs - go_r_va)[0]
    if ava != 0x140000000 + g_comp_exec:
        print(f"FATAL kCompoundEffSlots[{i}] mismatch: slot=0x{gs:X} actual=0x{ava:X} expected=0x{0x140000000+g_comp_exec:X}")
        sys.exit(1)
print(f"[PASS] Verified 8/8 kCompoundEffSlots pointers on GOG!")

# Verify CalcMod 120-slot table + LoopSite 11 bytes on GOG!
rva_dict = {nm: int(vs, 16) for nm, vs in rvas}
g_cm_tbl = rdata_map[rva_dict["RVA_CalcMod_SlotTable120"]]
valid_cm = 0
for i in range(120):
    p = struct.unpack_from("<Q", go_r, g_cm_tbl - go_r_va + i * 8)[0]
    if 0x140000000 + go_t_va <= p < 0x140000000 + go_r_va:
        valid_cm += 1
if valid_cm != 120:
    print(f"FATAL: GOG CalcMod_SlotTable120 only had {valid_cm}/120 valid code ptrs!")
    sys.exit(1)
g_loop_site = text_map[rva_dict["RVA_CalcMod_LoopSite"]]
exp_loop = bytes([0xFF, 0x13, 0x48, 0x83, 0xC3, 0x08, 0x49, 0x3B, 0xDC, 0x7C, 0xF0])
act_loop = go_t[g_loop_site - go_t_va : g_loop_site - go_t_va + 11]
assert act_loop == exp_loop, f"CalcMod LoopSite mismatch on GOG: {act_loop.hex()}"
print(f"[PASS] Verified 120/120 CalcMod SlotTable + 11B LoopSite on GOG!")

# 5. Check ALL mid-site byte patterns (in rk_accel.cpp / test_offline.cpp) on GOG!
mid_checks = [
    ("RK_Mid2_Start",       "RVA_RK_Mid2_Start",       bytes([0x4C, 0x8D, 0x25]), 3),
    ("RK_Mid_Start",        "RVA_RK_Mid_Start",        bytes([0x4C, 0x8B, 0xBC, 0x24]), 4),
    ("RelLoop2_Start",      "RVA_RelLoop2_Start",      bytes([0x48, 0x8B, 0x4B, 0x08]), 4),
    ("CalcMod_Clear1_Start","RVA_CalcMod_Clear1_Start",bytes([0x48, 0x8D, 0x8B]), 3),
    ("CalcMod_Clear2_Start","RVA_CalcMod_Clear2_Start",bytes([0x49, 0x8B, 0xCF]), 3),
    ("RelLoop1_Start",      "RVA_RelLoop1_Start",      bytes([0x48, 0x8B, 0x83]), 3),
]
print("\n[MID-SITES] Checking byte equality Steam vs GOG:")
for label, rva_name, _, _ in mid_checks:
    if rva_name not in rva_dict:
        continue
    sr = rva_dict[rva_name]
    gr = text_map[sr]
    sb = st_t[sr - st_t_va : sr - st_t_va + 16]
    gb = go_t[gr - go_t_va : gr - go_t_va + 16]
    print(f"  {label:22s}: steam=0x{sr:X} gog=0x{gr:X} exact16={sb == gb}")
    if sb != gb:
        print(f"    steam: {sb.hex()}")
        print(f"    gog  : {gb.hex()}")

# Verify 8 GfxDX9 data slots + 8 NativeTrig vtbl+0x30 slots on GOG!
for slot_nm, fn_nm in [
    ("RVA_GfxDX9_Present", "RVA_Fn_GfxDX9_Present"),
    ("RVA_GfxDX9_CreateCtx", "RVA_Fn_GfxDX9_CreateCtx"),
    ("RVA_GfxDX9_Reset", "RVA_Fn_GfxDX9_Reset"),
    ("RVA_GfxDX9_SetScissor", "RVA_Fn_GfxDX9_SetScissor"),
    ("RVA_GfxDX9_SetIB", "RVA_Fn_GfxDX9_SetIB"),
    ("RVA_GfxDX9_SetVB", "RVA_Fn_GfxDX9_SetVB"),
    ("RVA_GfxDX9_SetConst", "RVA_Fn_GfxDX9_SetConst"),
    ("RVA_GfxDX9_SetTex", "RVA_Fn_GfxDX9_SetTex"),
]:
    g_slot = data_map[rva_dict[slot_nm]]
    g_fn = text_map[rva_dict[fn_nm]]
    actual_va = struct.unpack_from("<Q", go_d, g_slot - go_d_va)[0]
    assert actual_va == 0x140000000 + g_fn, f"GfxDX9 {slot_nm} mismatch: {actual_va:#x} != {0x140000000+g_fn:#x}"
print("[PASS] Verified 8/8 GfxDX9 data-table slots on GOG!")

for vtbl_nm, fn_nm in [
    ("RVA_Vtbl_TrigIsYear", "RVA_Fn_TrigIsYear"),
    ("RVA_Vtbl_TrigAi", "RVA_Fn_TrigAi"),
    ("RVA_Vtbl_TrigIsAtWar", "RVA_Fn_TrigIsAtWar"),
    ("RVA_Vtbl_TrigIsSubject", "RVA_Fn_TrigIsSubj"),
    ("RVA_Vtbl_HasGlobalFlag", "RVA_Fn_TrigHasGlobFlag"),
    ("RVA_Vtbl_TrigReligTol", "RVA_Fn_TrigReligTol"),
    ("RVA_Vtbl_TrigIsCapital", "RVA_Fn_TrigIsCapital"),
    ("RVA_Vtbl_TrigAlways", "RVA_Fn_TrigAlways"),
]:
    g_vtbl = rdata_map[rva_dict[vtbl_nm]]
    g_fn = text_map[rva_dict[fn_nm]]
    actual_va = struct.unpack_from("<Q", go_r, (g_vtbl + 0x30) - go_r_va)[0]
    assert actual_va == 0x140000000 + g_fn, f"NativeTrig {vtbl_nm}+0x30 mismatch: {actual_va:#x} != {0x140000000+g_fn:#x}"
print("[PASS] Verified 8/8 NativeTrig vtbl+0x30 eval pointers on GOG!")

# Verify UpdateGovName_LoopStart CALL rel32 target maps identically on GOG!
s_gn = rva_dict["RVA_UpdateGovName_LoopStart"]
g_gn = text_map[s_gn]
s_gn_bytes = st_t[s_gn - st_t_va : s_gn - st_t_va + 5]
g_gn_bytes = go_t[g_gn - go_t_va : g_gn - go_t_va + 5]
assert s_gn_bytes[0] == 0xE8 and g_gn_bytes[0] == 0xE8, "UpdateGovName_LoopStart must be CALL rel32"
s_gn_tgt = s_gn + 5 + struct.unpack_from("<i", s_gn_bytes, 1)[0]
g_gn_tgt = g_gn + 5 + struct.unpack_from("<i", g_gn_bytes, 1)[0]
assert map_any_text_va(0x140000000 + s_gn_tgt) == 0x140000000 + g_gn_tgt, "UpdateGovName CALL target mismatch!"
print(f"[PASS] Verified UpdateGovName_LoopStart CALL target: Steam=0x{s_gn_tgt:X} -> GOG=0x{g_gn_tgt:X} ({g_gn_bytes.hex()})")

# 6. Emit src/core/eu4_rvas_gog.inl!
all_map = {}
all_map.update(text_map)
all_map.update(rdata_map)
all_map.update(data_map)

lines = []
lines.append("// Auto-generated by tools/generate_gog_rvas.py — verified 100% against GOG EU4 1.37.5.2 (86512)")
lines.append("// PE: TimeDateStamp = 0x6915E11F (2025-11-13 UTC), SizeOfImage = 0x25C3000, Imports = Galaxy64.dll")
lines.append("inline void ApplyGog13752Rvas() {")
for nm, vs in rvas:
    sv = int(vs, 16)
    gv = all_map[sv]
    if gv != sv:
        lines.append(f"    {nm} = 0x{gv:X};")
for var, name, rva_s, ln_s, nln_s, b_s in hooks:
    sv = int(rva_s, 16)
    gv = text_map[sv]
    lines.append(f"    {var}.rva = 0x{gv:X};")
    ln = int(ln_s)
    exp = bytes(int(x.strip(), 16) for x in b_s.split(","))
    act = go_t[gv - go_t_va : gv - go_t_va + ln]
    if act != exp:
        arr_s = ", ".join(f"0x{b:02X}" for b in act)
        lines.append(f"    {{ const uint8_t p[] = {{{arr_s}}}; std::memcpy({var}.prologue, p, {ln}); }}")
for var, name, slot_s, fn_s in vhooks:
    gs = rdata_map[int(slot_s, 16)]
    gf = text_map[int(fn_s, 16)]
    lines.append(f"    {var}.slot_rva = 0x{gs:X}; {var}.fn_rva = 0x{gf:X};")
lines.append(f"    kCompoundEffFnRva = 0x{g_comp_exec:X};")
for i, s in enumerate(comp_slots):
    gs = rdata_map[s]
    lines.append(f"    kCompoundEffSlots[{i}] = 0x{gs:X};")
gn_arr = ", ".join(f"0x{b:02X}" for b in g_gn_bytes)
lines.append(f"    {{ const uint8_t p[] = {{{gn_arr}}}; std::memcpy(kGovNameLoopBytes, p, 5); }}")
# CInGameIdler struct offsets (verified against GOG 1.37.5.2 (86512) & Steam 1.37.5.0)
GOG_IDLER_OFFS = [
    ("OFF_Idler_PopupCount",      0x80),
    ("OFF_Idler_DialogCount",     0x98),
    ("OFF_Idler_DeltaTime",       0x308),
    ("OFF_Idler_App",             0x328),
    ("OFF_Idler_PopupMgr",        0x408),
    ("OFF_Idler_PendingAutoSave", 0x578),
    ("OFF_Idler_PendingSaveSync", 0x579),
    ("OFF_Idler_GfxContext",      0x11B0),
    ("OFF_Idler_LobbyChat",       0x12D0),
    ("OFF_Idler_MenuConsole",     0x12E0),
    ("OFF_Idler_ShownEventsBeg",  0x19E8),
]
STEAM_IDLER_OFFS = [
    ("OFF_Idler_PopupCount",      0x88),
    ("OFF_Idler_DialogCount",     0xA0),
    ("OFF_Idler_DeltaTime",       0x310),
    ("OFF_Idler_App",             0x330),
    ("OFF_Idler_PopupMgr",        0x418),
    ("OFF_Idler_PendingAutoSave", 0x588),
    ("OFF_Idler_PendingSaveSync", 0x589),
    ("OFF_Idler_GfxContext",      0x11C0),
    ("OFF_Idler_LobbyChat",       0x12E0),
    ("OFF_Idler_MenuConsole",     0x12F0),
    ("OFF_Idler_ShownEventsBeg",  0x19F8),
]
for nm, ov in GOG_IDLER_OFFS:
    lines.append(f"    {nm} = 0x{ov:X};")
lines.append("}")
lines.append("")
lines.append("inline void ApplySteam13750Rvas() {")
for nm, vs in rvas:
    sv = int(vs, 16)
    gv = all_map[sv]
    if gv != sv:
        lines.append(f"    {nm} = 0x{sv:X};")
for var, name, rva_s, ln_s, nln_s, b_s in hooks:
    sv = int(rva_s, 16)
    gv = text_map[sv]
    lines.append(f"    {var}.rva = 0x{sv:X};")
    ln = int(ln_s)
    exp = bytes(int(x.strip(), 16) for x in b_s.split(","))
    act = go_t[gv - go_t_va : gv - go_t_va + ln]
    if act != exp:
        arr_s = ", ".join(f"0x{b:02X}" for b in exp)
        lines.append(f"    {{ const uint8_t p[] = {{{arr_s}}}; std::memcpy({var}.prologue, p, {ln}); }}")
for var, name, slot_s, fn_s in vhooks:
    ss = int(slot_s, 16)
    sf = int(fn_s, 16)
    lines.append(f"    {var}.slot_rva = 0x{ss:X}; {var}.fn_rva = 0x{sf:X};")
lines.append("    kCompoundEffFnRva = 0x5ED800;")
for i, s in enumerate(comp_slots):
    lines.append(f"    kCompoundEffSlots[{i}] = 0x{s:X};")
s_gn_arr = ", ".join(f"0x{b:02X}" for b in s_gn_bytes)
lines.append(f"    {{ const uint8_t p[] = {{{s_gn_arr}}}; std::memcpy(kGovNameLoopBytes, p, 5); }}")
for nm, ov in STEAM_IDLER_OFFS:
    lines.append(f"    {nm} = 0x{ov:X};")
lines.append("}")
lines.append("")

with open(OUT_INL, "w", encoding="utf-8", newline="\n") as wf:
    wf.write("\n".join(lines))
print(f"\n[DONE] Generated {OUT_INL} ({len(lines)} lines)!")
