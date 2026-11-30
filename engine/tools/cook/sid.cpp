// cook music import, for a Commodore 64's SID tune (.sid, PSID or RSID): its 6502 code run, a tune of it chosen, and what
// it has the SID chip play, frame by frame, made into an XM to change in a tracker: each of the SID's three voices a
// channel, its notes on rows, its pitch moving and its loudness as effects, its waves as samples. The tune as written,
// not its sound exactly: its filter is a simple one, made into the samples of the notes that go through it, and a
// held note's sound doesn't change as the SID's might.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "xm.h"

namespace
{
    using u8 = unsigned char;
    using u16 = unsigned short;
    using Bytes = std::vector<u8>;

    // --- The 6502 ---

    enum Mode : u8 { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IND, IZX, IZY, REL };
    enum Op : u8
    {
        ADC, AND, ASL, BCC, BCS, BEQ, BIT, BMI, BNE, BPL, BRK, BVC, BVS, CLC, CLD, CLI, CLV, CMP, CPX, CPY, DEC, DEX, DEY, EOR,
        INC, INX, INY, JMP, JSR, LDA, LDX, LDY, LSR, NOP, ORA, PHA, PHP, PLA, PLP, ROL, ROR, RTI, RTS, SBC, SEC, SED, SEI, STA,
        STX, STY, TAX, TAY, TSX, TXA, TXS, TYA,
        LAX, SAX, DCP, ISC, SLO, RLA, SRE, RRA, ANC, ALR, ARR, SBX, KIL,   // those a 6502 does that it wasn't meant to
    };

    struct Code
    {
        Op op = NOP;
        Mode mode = IMP;
    };

    // Every opcode: what it does and how it finds what it works on. Those never made, a NOP.
    const Code* codes()
    {
        static Code table[256];
        static bool made = false;
        if (made) return table;
        made = true;
        const auto set = [](Op op, std::initializer_list<std::pair<int, Mode>> list) {
            for (const auto& [code, mode] : list) table[code] = { op, mode };
        };
        const auto group = [&](Op op, int imm, int zp, int zpx, int abs, int abx, int aby, int izx, int izy) {
            if (imm >= 0) set(op, { { imm, IMM } });
            set(op, { { zp, ZP }, { zpx, ZPX }, { abs, ABS }, { abx, ABX }, { aby, ABY }, { izx, IZX }, { izy, IZY } });
        };
        group(ADC, 0x69, 0x65, 0x75, 0x6D, 0x7D, 0x79, 0x61, 0x71);
        group(AND, 0x29, 0x25, 0x35, 0x2D, 0x3D, 0x39, 0x21, 0x31);
        group(CMP, 0xC9, 0xC5, 0xD5, 0xCD, 0xDD, 0xD9, 0xC1, 0xD1);
        group(EOR, 0x49, 0x45, 0x55, 0x4D, 0x5D, 0x59, 0x41, 0x51);
        group(LDA, 0xA9, 0xA5, 0xB5, 0xAD, 0xBD, 0xB9, 0xA1, 0xB1);
        group(ORA, 0x09, 0x05, 0x15, 0x0D, 0x1D, 0x19, 0x01, 0x11);
        group(SBC, 0xE9, 0xE5, 0xF5, 0xED, 0xFD, 0xF9, 0xE1, 0xF1);
        set(SBC, { { 0xEB, IMM } });
        set(STA, { { 0x85, ZP }, { 0x95, ZPX }, { 0x8D, ABS }, { 0x9D, ABX }, { 0x99, ABY }, { 0x81, IZX }, { 0x91, IZY } });
        for (auto [op, base] : { std::pair{ ASL, 0x00 }, std::pair{ ROL, 0x20 }, std::pair{ LSR, 0x40 }, std::pair{ ROR, 0x60 } })
            set(op, { { base + 0x0A, ACC }, { base + 0x06, ZP }, { base + 0x16, ZPX }, { base + 0x0E, ABS }, { base + 0x1E, ABX } });
        set(DEC, { { 0xC6, ZP }, { 0xD6, ZPX }, { 0xCE, ABS }, { 0xDE, ABX } });
        set(INC, { { 0xE6, ZP }, { 0xF6, ZPX }, { 0xEE, ABS }, { 0xFE, ABX } });
        set(BIT, { { 0x24, ZP }, { 0x2C, ABS } });
        set(CPX, { { 0xE0, IMM }, { 0xE4, ZP }, { 0xEC, ABS } });
        set(CPY, { { 0xC0, IMM }, { 0xC4, ZP }, { 0xCC, ABS } });
        set(LDX, { { 0xA2, IMM }, { 0xA6, ZP }, { 0xB6, ZPY }, { 0xAE, ABS }, { 0xBE, ABY } });
        set(LDY, { { 0xA0, IMM }, { 0xA4, ZP }, { 0xB4, ZPX }, { 0xAC, ABS }, { 0xBC, ABX } });
        set(STX, { { 0x86, ZP }, { 0x96, ZPY }, { 0x8E, ABS } });
        set(STY, { { 0x84, ZP }, { 0x94, ZPX }, { 0x8C, ABS } });
        set(JMP, { { 0x4C, ABS }, { 0x6C, IND } });
        set(JSR, { { 0x20, ABS } });
        for (auto [op, code] : { std::pair{ BPL, 0x10 }, std::pair{ BMI, 0x30 }, std::pair{ BVC, 0x50 }, std::pair{ BVS, 0x70 }, std::pair{ BCC, 0x90 },
                                 std::pair{ BCS, 0xB0 }, std::pair{ BNE, 0xD0 }, std::pair{ BEQ, 0xF0 } })
            set(op, { { code, REL } });
        for (auto [op, code] : { std::pair{ BRK, 0x00 }, std::pair{ CLC, 0x18 }, std::pair{ CLD, 0xD8 }, std::pair{ CLI, 0x58 }, std::pair{ CLV, 0xB8 },
                                 std::pair{ DEX, 0xCA }, std::pair{ DEY, 0x88 }, std::pair{ INX, 0xE8 }, std::pair{ INY, 0xC8 }, std::pair{ NOP, 0xEA },
                                 std::pair{ PHA, 0x48 }, std::pair{ PHP, 0x08 }, std::pair{ PLA, 0x68 }, std::pair{ PLP, 0x28 }, std::pair{ RTI, 0x40 },
                                 std::pair{ RTS, 0x60 }, std::pair{ SEC, 0x38 }, std::pair{ SED, 0xF8 }, std::pair{ SEI, 0x78 }, std::pair{ TAX, 0xAA },
                                 std::pair{ TAY, 0xA8 }, std::pair{ TSX, 0xBA }, std::pair{ TXA, 0x8A }, std::pair{ TXS, 0x9A }, std::pair{ TYA, 0x98 } })
            set(op, { { code, IMP } });
        // Those it wasn't meant to do, that SID players use.
        set(LAX, { { 0xA7, ZP }, { 0xB7, ZPY }, { 0xAF, ABS }, { 0xBF, ABY }, { 0xA3, IZX }, { 0xB3, IZY }, { 0xAB, IMM } });
        set(SAX, { { 0x87, ZP }, { 0x97, ZPY }, { 0x8F, ABS }, { 0x83, IZX } });
        for (auto [op, base] : { std::pair{ SLO, 0x00 }, std::pair{ RLA, 0x20 }, std::pair{ SRE, 0x40 }, std::pair{ RRA, 0x60 }, std::pair{ DCP, 0xC0 }, std::pair{ ISC, 0xE0 } })
            set(op, { { base + 0x07, ZP }, { base + 0x17, ZPX }, { base + 0x0F, ABS }, { base + 0x1F, ABX }, { base + 0x1B, ABY }, { base + 0x03, IZX }, { base + 0x13, IZY } });
        set(ANC, { { 0x0B, IMM }, { 0x2B, IMM } });
        set(ALR, { { 0x4B, IMM } });
        set(ARR, { { 0x6B, IMM } });
        set(SBX, { { 0xCB, IMM } });
        for (int c : { 0x1A, 0x3A, 0x5A, 0x7A, 0xDA, 0xFA }) table[c] = { NOP, IMP };
        for (int c : { 0x80, 0x82, 0x89, 0xC2, 0xE2 }) table[c] = { NOP, IMM };
        for (int c : { 0x04, 0x44, 0x64 }) table[c] = { NOP, ZP };
        for (int c : { 0x14, 0x34, 0x54, 0x74, 0xD4, 0xF4 }) table[c] = { NOP, ZPX };
        table[0x0C] = { NOP, ABS };
        for (int c : { 0x1C, 0x3C, 0x5C, 0x7C, 0xDC, 0xFC }) table[c] = { NOP, ABX };
        for (int c : { 0x02, 0x12, 0x22, 0x32, 0x42, 0x52, 0x62, 0x72, 0x92, 0xB2, 0xD2, 0xF2 }) table[c] = { KIL, IMP };
        return table;
    }

    // A C64 as a SID tune needs it: 64K of memory, the SID's registers as they are written, the CIA's timer, and the
    // processor port that says whether the I/O can be seen.
    struct C64
    {
        u8 mem[65536] = {};
        u8 sid[32] = {};
        u8 cia[16] = {};
        bool triggered[3] = {};   // a voice's gate come on within the frame, though it may be on already, or off again
        u8 a = 0, x = 0, y = 0, sp = 0xFF, p = 0x24;
        u16 pc = 0;
        unsigned random = 12345;

        enum : u8 { C = 1, Z = 2, I = 4, D = 8, B = 16, U = 32, V = 64, N = 128 };

        bool io() const { return (mem[1] & 3) != 0 && (mem[1] & 4) != 0; }

        u8 read(u16 at)
        {
            if (at >= 0xD000 && at < 0xE000 && io())
            {
                if (at >= 0xD400 && at < 0xD800)
                {
                    const int r = at & 31;
                    if (r == 0x1B)   // voice 3's wave, as some read it for chance
                    {
                        random = random * 1103515245u + 12345u;
                        return static_cast<u8>(random >> 16);
                    }
                    return r == 0x1C ? 0 : 0;
                }
                if (at >= 0xDC00 && at < 0xDD00) return cia[at & 15];
                if (at == 0xD012) return static_cast<u8>(random++);   // the raster line, as waited for
                if (at == 0xD011) return 0;
                return mem[at];
            }
            return mem[at];
        }

        void write(u16 at, u8 v)
        {
            if (at >= 0xD000 && at < 0xE000 && io())
            {
                if (at >= 0xD400 && at < 0xD800)
                {
                    const int r = at & 31;
                    // A gate written on after off, even within the same frame: a note begins again.
                    if (r < 21 && r % 7 == 4 && (v & 1) && !(sid[r] & 1)) triggered[r / 7] = true;
                    sid[r] = v;
                    return;
                }
                if (at >= 0xDC00 && at < 0xDD00) { cia[at & 15] = v; return; }
            }
            mem[at] = v;
        }

        u16 word(u16 at) { return static_cast<u16>(read(at) | read(static_cast<u16>(at + 1)) << 8); }
        void push(u8 v) { mem[0x100 + sp--] = v; }
        u8 pull() { return mem[0x100 + ++sp]; }
        void flags(u8 v) { p = static_cast<u8>((p & ~(Z | N)) | (v ? 0 : Z) | (v & N)); }

        void adc(u8 v)
        {
            if (p & D)
            {
                int lo = (a & 15) + (v & 15) + (p & C), hi = (a >> 4) + (v >> 4);
                if (lo > 9) { lo += 6; hi++; }
                const int sum = a + v + (p & C);
                p = static_cast<u8>((p & ~(Z | N | V | C)) | ((sum & 0xFF) ? 0 : Z) | ((hi << 4) & N) | (((a ^ (hi << 4)) & ~(a ^ v) & 0x80) ? V : 0));
                if (hi > 9) hi += 6;
                if (hi > 15) p |= C;
                a = static_cast<u8>((hi << 4) | (lo & 15));
                return;
            }
            const int sum = a + v + (p & C);
            p = static_cast<u8>((p & ~(C | V)) | (sum > 255 ? C : 0) | ((~(a ^ v) & (a ^ sum) & 0x80) ? V : 0));
            a = static_cast<u8>(sum);
            flags(a);
        }

        void sbc(u8 v)
        {
            if (p & D)
            {
                const int borrow = (p & C) ? 0 : 1;
                int lo = (a & 15) - (v & 15) - borrow, hi = (a >> 4) - (v >> 4);
                if (lo < 0) { lo -= 6; hi--; }
                if (hi < 0) hi -= 6;
                const int diff = a - v - borrow;
                p = static_cast<u8>((p & ~(Z | N | V | C)) | (diff >= 0 ? C : 0) | ((diff & 0xFF) ? 0 : Z) | (diff & N) | (((a ^ v) & (a ^ diff) & 0x80) ? V : 0));
                a = static_cast<u8>((hi << 4) | (lo & 15));
                return;
            }
            adc(static_cast<u8>(~v));
        }

        void compare(u8 r, u8 v)
        {
            p = static_cast<u8>((p & ~C) | (r >= v ? C : 0));
            flags(static_cast<u8>(r - v));
        }

        // A routine run until it returns to where it was called from (pc 0xFFFF), or comes to the C64's own code for
        // the end of an interrupt, or it has run too long; false if it never ended.
        bool call(u16 at, u8 acc, long most, bool interrupt)
        {
            pc = at;
            a = acc;
            push(0xFF);
            push(interrupt ? 0xFF : 0xFE);
            if (interrupt) push(p);
            const Code* table = codes();
            for (long n = 0; n < most; n++)
            {
                if (pc == 0xFFFF) return true;
                // The ROM's ends of an interrupt, when the ROM is there: the routine is over.
                if ((mem[1] & 2) && (pc == 0xEA31 || pc == 0xEA7E || pc == 0xEA81 || pc == 0xFEBC)) return true;
                const u8 opcode = read(pc++);
                const Code c = table[opcode];
                u16 ad = 0;
                switch (c.mode)
                {
                case IMM: ad = pc++; break;
                case ZP: ad = read(pc++); break;
                case ZPX: ad = static_cast<u8>(read(pc++) + x); break;
                case ZPY: ad = static_cast<u8>(read(pc++) + y); break;
                case ABS: ad = word(pc); pc += 2; break;
                case ABX: ad = static_cast<u16>(word(pc) + x); pc += 2; break;
                case ABY: ad = static_cast<u16>(word(pc) + y); pc += 2; break;
                case IND:
                {
                    const u16 w = word(pc);
                    pc += 2;
                    ad = static_cast<u16>(read(w) | read(static_cast<u16>((w & 0xFF00) | ((w + 1) & 0xFF))) << 8);   // as the 6502 wraps it
                    break;
                }
                case IZX:
                {
                    const u8 z = static_cast<u8>(read(pc++) + x);
                    ad = static_cast<u16>(mem[z] | mem[static_cast<u8>(z + 1)] << 8);
                    break;
                }
                case IZY:
                {
                    const u8 z = read(pc++);
                    ad = static_cast<u16>((mem[z] | mem[static_cast<u8>(z + 1)] << 8) + y);
                    break;
                }
                case REL: ad = static_cast<u16>(pc + 1 + static_cast<signed char>(read(pc))); pc++; break;
                default: break;
                }
                const auto shift = [&](u8 v, int how) -> u8 {   // 0 ASL, 1 ROL, 2 LSR, 3 ROR
                    const int carry = p & C;
                    u8 out = 0;
                    if (how < 2) { p = static_cast<u8>((p & ~C) | (v >> 7)); out = static_cast<u8>(v << 1 | (how == 1 ? carry : 0)); }
                    else { p = static_cast<u8>((p & ~C) | (v & 1)); out = static_cast<u8>(v >> 1 | (how == 3 ? carry << 7 : 0)); }
                    flags(out);
                    return out;
                };
                const auto modify = [&](int how) {
                    if (c.mode == ACC) a = shift(a, how);
                    else write(ad, shift(read(ad), how));
                };
                const auto branch = [&](bool go) { if (go) pc = ad; };
                switch (c.op)
                {
                case ADC: adc(read(ad)); break;
                case SBC: sbc(read(ad)); break;
                case AND: a &= read(ad); flags(a); break;
                case ORA: a |= read(ad); flags(a); break;
                case EOR: a ^= read(ad); flags(a); break;
                case ASL: modify(0); break;
                case ROL: modify(1); break;
                case LSR: modify(2); break;
                case ROR: modify(3); break;
                case BIT:
                {
                    const u8 v = read(ad);
                    p = static_cast<u8>((p & ~(Z | V | N)) | ((a & v) ? 0 : Z) | (v & (V | N)));
                    break;
                }
                case BPL: branch(!(p & N)); break;
                case BMI: branch(p & N); break;
                case BVC: branch(!(p & V)); break;
                case BVS: branch(p & V); break;
                case BCC: branch(!(p & C)); break;
                case BCS: branch(p & C); break;
                case BNE: branch(!(p & Z)); break;
                case BEQ: branch(p & Z); break;
                case BRK: return true;   // a tune that comes to one has stopped
                case CLC: p &= ~C; break;
                case CLD: p &= ~D; break;
                case CLI: p &= ~I; break;
                case CLV: p &= ~V; break;
                case SEC: p |= C; break;
                case SED: p |= D; break;
                case SEI: p |= I; break;
                case CMP: compare(a, read(ad)); break;
                case CPX: compare(x, read(ad)); break;
                case CPY: compare(y, read(ad)); break;
                case DEC: { const u8 v = static_cast<u8>(read(ad) - 1); write(ad, v); flags(v); break; }
                case INC: { const u8 v = static_cast<u8>(read(ad) + 1); write(ad, v); flags(v); break; }
                case DEX: flags(--x); break;
                case DEY: flags(--y); break;
                case INX: flags(++x); break;
                case INY: flags(++y); break;
                case JMP: pc = ad; break;
                case JSR: pc--; push(static_cast<u8>(pc >> 8)); push(static_cast<u8>(pc)); pc = ad; break;
                case RTS: pc = static_cast<u16>(pull() | pull() << 8); pc++; break;
                case RTI: p = static_cast<u8>(pull() | U); pc = static_cast<u16>(pull() | pull() << 8); break;
                case LDA: a = read(ad); flags(a); break;
                case LDX: x = read(ad); flags(x); break;
                case LDY: y = read(ad); flags(y); break;
                case STA: write(ad, a); break;
                case STX: write(ad, x); break;
                case STY: write(ad, y); break;
                case PHA: push(a); break;
                case PHP: push(p | B | U); break;
                case PLA: a = pull(); flags(a); break;
                case PLP: p = static_cast<u8>(pull() | U); break;
                case TAX: x = a; flags(x); break;
                case TAY: y = a; flags(y); break;
                case TSX: x = sp; flags(x); break;
                case TXA: a = x; flags(a); break;
                case TXS: sp = x; break;
                case TYA: a = y; flags(a); break;
                case NOP: break;
                case LAX: a = x = read(ad); flags(a); break;
                case SAX: write(ad, static_cast<u8>(a & x)); break;
                case DCP: { const u8 v = static_cast<u8>(read(ad) - 1); write(ad, v); compare(a, v); break; }
                case ISC: { const u8 v = static_cast<u8>(read(ad) + 1); write(ad, v); sbc(v); break; }
                case SLO: { const u8 v = shift(read(ad), 0); write(ad, v); a |= v; flags(a); break; }
                case RLA: { const u8 v = shift(read(ad), 1); write(ad, v); a &= v; flags(a); break; }
                case SRE: { const u8 v = shift(read(ad), 2); write(ad, v); a ^= v; flags(a); break; }
                case RRA: { const u8 v = shift(read(ad), 3); write(ad, v); adc(v); break; }
                case ANC: a &= read(ad); flags(a); p = static_cast<u8>((p & ~C) | (a >> 7)); break;
                case ALR: a &= read(ad); a = shift(a, 2); break;
                case ARR: a &= read(ad); a = shift(a, 3); p = static_cast<u8>((p & ~(C | V)) | ((a >> 6) & 1) | (((a >> 6) ^ (a >> 5)) & 1 ? V : 0)); break;
                case SBX: { const int v = (a & x) - read(ad); x = static_cast<u8>(v); p = static_cast<u8>((p & ~C) | (v >= 0 ? C : 0)); flags(x); break; }
                case KIL: return false;
                }
            }
            return false;
        }
    };

    // --- The tune ---

    struct Sid
    {
        bool rsid = false, ntsc = false;
        bool for8580 = false;   // the later SID, whose filter is the one made here
        int version = 0, songs = 1, start = 1;
        u16 load = 0, init = 0, play = 0;
        unsigned speed = 0;
        std::string name, author, released;
        Bytes data;
    };

    std::string text(const u8* at)
    {
        std::string s;
        for (int k = 0; k < 32 && at[k]; k++)
        {
            const u8 c = at[k];
            if (c < 0x80) s += static_cast<char>(c);
            else { s += static_cast<char>(0xC0 | c >> 6); s += static_cast<char>(0x80 | (c & 0x3F)); }   // Latin-1, as UTF-8
        }
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }

    bool readSid(const Bytes& f, Sid& s, std::string& why)
    {
        if (f.size() < 0x76 || (memcmp(f.data(), "PSID", 4) && memcmp(f.data(), "RSID", 4)))
        {
            why = "it isn't a SID tune: a PSID or RSID file";
            return false;
        }
        const auto be = [&](size_t at) { return static_cast<unsigned>(f[at] << 8 | f[at + 1]); };
        s.rsid = f[0] == 'R';
        s.version = static_cast<int>(be(4));
        const unsigned offset = be(6);
        s.load = static_cast<u16>(be(8));
        s.init = static_cast<u16>(be(10));
        s.play = static_cast<u16>(be(12));
        s.songs = std::max(1u, be(14));
        s.start = std::max(1u, std::min(be(16), static_cast<unsigned>(s.songs)));
        s.speed = be(18) << 16 | be(20);
        s.name = text(&f[0x16]);
        s.author = text(&f[0x36]);
        s.released = text(&f[0x56]);
        if (s.version >= 2 && f.size() >= 0x7C)
        {
            s.ntsc = ((be(0x76) >> 2) & 3) == 2;
            s.for8580 = ((be(0x76) >> 4) & 3) == 2;
        }
        if (offset >= f.size())
        {
            why = "it has no code";
            return false;
        }
        s.data.assign(f.begin() + offset, f.end());
        if (s.load == 0 && s.data.size() >= 2)
        {
            s.load = static_cast<u16>(s.data[0] | s.data[1] << 8);
            s.data.erase(s.data.begin(), s.data.begin() + 2);
        }
        if (s.init == 0) s.init = s.load;
        return true;
    }

    // What the SID was told to play, one frame: each voice's frequency, pulse width and control, and its envelope's.
    struct Voice
    {
        unsigned freq = 0, pulse = 0;
        u8 control = 0, ad = 0, sr = 0;
        bool triggered = false;   // its gate came on in the frame
        bool muted = false;       // not heard: the third, switched off, or through the filter with none of its kinds on
    };

    struct Frame
    {
        Voice voice[3];
        u8 volume = 15;
        unsigned cutoff = 0;            // the filter's, 0 to 2047
        u8 resonance = 0, route = 0;    // 0 to 15; which voices go through it, a bit each
        u8 kinds = 0;                   // low, band and high pass, a bit each
    };

    // The tune played for so many frames, at the rate it asks for; false, with why, if its code won't run.
    bool record(const Sid& s, int tune, int frames, std::vector<Frame>& out, double& rate, std::string& why)
    {
        static C64 c;   // big: not on the stack
        c = C64{};
        c.mem[1] = 0x37;
        if (s.load + s.data.size() > 65536)
        {
            why = "its code runs past the end of memory";
            return false;
        }
        memcpy(&c.mem[s.load], s.data.data(), s.data.size());
        c.mem[0x0314] = 0x31;   // the ROM's interrupt vector, as it is at power on
        c.mem[0x0315] = 0xEA;
        const double clock = s.ntsc ? 1022727.0 : 985248.0;
        c.call(s.init, static_cast<u8>(tune - 1), 2000000, false);
        // Its rate: the screen's, or, if it says so, its CIA timer's.
        const bool cia = (s.speed >> std::min(tune - 1, 31)) & 1;
        rate = s.ntsc ? 60 : 50;
        const unsigned timer = c.cia[4] | c.cia[5] << 8;
        if ((cia || s.rsid) && timer > 0) rate = clock / (timer + 1);
        if (!cia && !s.rsid) rate = s.ntsc ? 60 : 50;
        // What to call each frame: its play routine; or, if it has none, the interrupt it put in place.
        u16 play = s.play;
        bool interrupt = false;
        if (play == 0)
        {
            play = (c.mem[1] & 2) ? static_cast<u16>(c.mem[0x0314] | c.mem[0x0315] << 8) : static_cast<u16>(c.mem[0xFFFE] | c.mem[0xFFFF] << 8);
            interrupt = true;
            if (play == 0xEA31 || play == 0)
            {
                why = "it sets up no way to be played that can be followed here (an RSID that needs a whole C64)";
                return false;
            }
        }
        out.resize(static_cast<size_t>(frames));
        for (int f = 0; f < frames; f++)
        {
            c.sp = 0xFF;
            c.triggered[0] = c.triggered[1] = c.triggered[2] = false;
            c.call(play, 0, 200000, interrupt);
            Frame& fr = out[static_cast<size_t>(f)];
            for (int v = 0; v < 3; v++)
            {
                const u8* r = &c.sid[v * 7];
                fr.voice[v] = { static_cast<unsigned>(r[0] | r[1] << 8), static_cast<unsigned>((r[2] | r[3] << 8) & 0xFFF), r[4], r[5], r[6], c.triggered[v] };
            }
            fr.volume = c.sid[0x18] & 15;
            fr.cutoff = (c.sid[0x15] & 7) | c.sid[0x16] << 3;
            fr.resonance = c.sid[0x17] >> 4;
            fr.route = c.sid[0x17] & 7;
            fr.kinds = (c.sid[0x18] >> 4) & 7;
            for (int v = 0; v < 3; v++)
                fr.voice[v].muted = ((fr.route >> v) & 1) ? fr.kinds == 0 : v == 2 && (c.sid[0x18] & 0x80);
        }
        return true;
    }

    // Where the tune comes round again: the earliest frame from which it plays again what it played a while before,
    // all of it and some seconds more; the while the shortest that is, two seconds or more, with notes in it (a tune
    // that has ended is silence over and over). The whiles tried: those after which the notes it ends with, the last
    // seconds followed, were begun before (some players drift from what they played, a voice a frame out, long after
    // coming round, so that what it does at the end is not quite what it did). Its pulses' widths aren't compared:
    // many players sweep them on and on, not begun again as the tune is. A length of 0 if it doesn't come round.
    struct Round
    {
        size_t from = 0, length = 0;
    };

    bool same(const Frame& a, const Frame& b)
    {
        if (a.volume != b.volume) return false;
        for (int v = 0; v < 3; v++)
        {
            const Voice &x = a.voice[v], &y = b.voice[v];
            if (x.freq != y.freq || x.control != y.control || x.ad != y.ad || x.sr != y.sr || x.triggered != y.triggered) return false;
        }
        return true;
    }

    Round roundOf(const std::vector<Frame>& f, double rate)
    {
        const size_t n = f.size(), window = static_cast<size_t>(8 * rate), shortest = static_cast<size_t>(2 * rate);
        Round best;
        if (n < 3 * window) return best;
        // Each frame's notes begun, to find the whiles by; and all of it, to find where it comes round.
        std::vector<unsigned long long> begun(n), all(n);
        for (size_t i = 0; i < n; i++)
        {
            unsigned long long x = 1469598103934665603ULL, y = x;
            const auto mix = [](unsigned long long& into, unsigned value) { into = (into ^ value) * 1099511628211ULL; };
            mix(y, f[i].volume);
            for (const Voice& v : f[i].voice)
            {
                mix(x, v.triggered ? v.freq | 1u << 16 : 0);
                mix(y, v.freq);
                mix(y, v.control | v.ad << 8 | v.sr << 16 | (v.triggered ? 1u << 24 : 0));
            }
            begun[i] = x;
            all[i] = y;
        }
        // No notes begun in its last seconds: it has ended, not come round.
        bool ending = false;
        for (size_t i = n - window; i < n && !ending; i++)
            for (const Voice& v : f[i].voice) ending = ending || (v.triggered && (v.control & 0xF0));
        if (!ending) return best;
        for (size_t length = shortest; 2 * length + window <= n; length++)
        {
            bool match = true;
            for (size_t i = n - window; i < n && match; i++) match = begun[i] == begun[i - length];
            if (!match) continue;
            // The first stretch, as long as the while and the seconds more, that is what it was a while before.
            size_t run = 0, from = 0;
            bool found = false;
            for (size_t i = 0; i + length < n && (!best.length || i < best.from + length + window); i++)
            {
                run = all[i] == all[i + length] && same(f[i], f[i + length]) ? run + 1 : 0;
                if (run >= length + window)
                {
                    from = i + 1 - run;
                    found = true;
                    break;
                }
            }
            if (!found || (best.length && from >= best.from)) continue;
            bool notes = false;
            for (size_t i = from; i < from + length && !notes; i++)
                for (const Voice& v : f[i].voice) notes = notes || (v.triggered && (v.control & 0xF0));
            if (notes) best = { from, length };
        }
        return best;
    }

    // The longest a tune is followed, to find where it comes round.
    const double kLongest = 1200;

    // --- Into a MOD ---

    // A SID frequency number as hertz.
    double hertzOf(unsigned freq, bool ntsc) { return freq * (ntsc ? 1022727.0 : 985248.0) / 16777216.0; }

    // A voice's sound, by its wave: noise, a pulse of some width, saw, triangle; -1 for none.
    int soundOf(const Voice& v)
    {
        if (v.muted) return -1;
        const int wave = v.control >> 4;
        if (wave & 8) return 0;
        if (wave & 4)
        {
            double w = v.pulse / 4096.0;
            if (w > 0.5) w = 1 - w;
            static const double widths[] = { 0.0625, 0.125, 0.25, 0.375, 0.5 };
            int best = 0;
            for (int k = 1; k < 5; k++) if (fabs(widths[k] - w) < fabs(widths[best] - w)) best = k;
            return 1 + best;
        }
        if (wave & 2) return 6;
        if (wave & 1) return 7;
        return -1;
    }

    const char* const kSoundNames[] = { "noise", "pulse 6%", "pulse 12%", "pulse 25%", "pulse 37%", "pulse 50%", "saw", "triangle" };

    // A sound's sample: a wave of 32 samples, 2^octave times as long, so C-2 is its note that many octaves lower, looped;
    // noise, a long run of it.
    std::vector<signed char> sampleOf(int sound, int octaves)
    {
        std::vector<signed char> d;
        if (sound == 0)
        {
            unsigned r = 0x7FFFF8;
            for (int k = 0; k < 16384; k++)
            {
                r = r * 1103515245u + 12345u;
                d.push_back(static_cast<signed char>((static_cast<int>(r >> 24 & 0xFF) - 128) * 3 / 5));   // as loud as the waves are
            }
            return d;
        }
        const int len = 32 << octaves;
        static const double widths[] = { 0, 0.0625, 0.125, 0.25, 0.375, 0.5 };
        for (int cycle = 0; cycle < std::max(1, 512 / len); cycle++)
            for (int k = 0; k < len; k++)
            {
                const double f = static_cast<double>(k) / len;
                const double v = sound <= 5 ? (f < widths[sound] ? 1 : -1) : sound == 6 ? 2 * f - 1 : 1 - 4 * fabs(f - 0.5);
                d.push_back(static_cast<signed char>(lround(v * 100)));
            }
        return d;
    }

    // The envelope of a voice, frame by frame, as the SID's goes (as reSID has it): a count of 0 to 255, up one each so
    // many of the chip's cycles as it attacks, down one each so many times as many again as it decays and is let go,
    // the lower it is the longer, so that it falls fast and then slowly; it stops at the sustain's level. 0 to 1.
    struct Envelope
    {
        int count = 0;
        double cycles = 0;   // towards its next step
        int stage = 3;       // 0 attack, 1 decay and sustain, 3 release
        bool gate = false;

        double step(const Voice& v, double ms)
        {
            static const int periods[16] = { 9, 32, 63, 95, 149, 220, 267, 313, 392, 977, 1954, 3126, 3907, 11720, 19532, 31251 };
            const bool on = (v.control & 1) && !(v.control & 8);
            if (on && (!gate || v.triggered)) stage = 0;
            if (!on) stage = 3;
            gate = on;
            const int sustain = (v.sr >> 4) * 17;
            cycles += ms * 985.248;
            for (;;)
            {
                int period = periods[v.ad >> 4];
                if (stage != 0)
                {
                    if (count == 0 || (stage == 1 && count <= sustain))
                    {
                        cycles = 0;
                        break;
                    }
                    const int slower = count > 0x5D ? 1 : count > 0x36 ? 2 : count > 0x1A ? 4 : count > 0x0E ? 8 : count > 0x06 ? 16 : 30;
                    period = periods[stage == 1 ? v.ad & 15 : v.sr & 15] * slower;
                }
                if (cycles < period) break;
                cycles -= period;
                if (stage != 0) count--;
                else if (++count >= 255)
                {
                    count = 255;
                    stage = 1;
                }
            }
            return count / 255.0;
        }
    };

    // The filter's cutoff in hertz, as measured from reSIDfp (sidplayfp's, a low pass's 3 dB down on white noise, at
    // each 64th setting): a 6581's slowly up to 256, then fast; an 8580's evenly, up to 13,900.
    bool gFor8580 = false;
    double cutoffHz(unsigned cutoff)
    {
        static const int m6581[] = { 344, 355, 355, 398, 441, 613, 925, 1431, 1808, 2637, 3811, 4511, 5297, 6686, 7579, 9140, 9323,
                                     10142, 12015, 12661, 13436, 15719, 15730, 16203, 16214, 17732, 17990, 18313, 20047, 21081, 21253, 21630, 22050 };
        static const int m8580[] = { 30, 441, 872, 1281, 1862, 2250, 2637, 2971, 3596, 3940, 4328, 4726, 5157, 5813, 6384, 6546, 7009,
                                     7245, 7934, 8128, 8624, 9043, 9571, 9948, 10917, 11326, 11444, 11595, 11950, 12532, 12790, 13501, 13867 };
        const int* hz = gFor8580 ? m8580 : m6581;
        const double at = std::min(2047u, cutoff) / 64.0;
        const int k = std::min(31, static_cast<int>(at));
        return hz[k] + (at - k) * (hz[k + 1] - hz[k]);
    }

    // A 6581's filter, as reSIDfp has it, gives what goes through it 3 dB quieter, and its band pass lets the low end by
    // at 18 dB down; an 8580's is as the book has it.
    double asChipFilters(double in, double out, int kinds)
    {
        if (gFor8580) return out;
        return 0.7 * out + ((kinds & 2) ? 0.125 * in : 0);
    }

    // A voice's filter, a frame, for telling sounds apart: its kinds, resonance (to a quarter), and cutoff in octaves
    // from the voice's pitch (what it does to a note is the same at any pitch); coarsely, so that a sweep doesn't make
    // each note an instrument of its own. 0 if it doesn't go through the filter, or one that lets nearly all of it by
    // (a low pass four octaves or more above the note, a high pass three below).
    int filterOf(const Frame& fr, int v, const Voice& vo)
    {
        if (!((fr.route >> v) & 1) || fr.kinds == 0) return 0;
        const double hz = std::max(1.0, vo.freq * 985248.0 / 16777216.0);
        const int from = std::max(-3, std::min(4, static_cast<int>(lround(log2(cutoffHz(fr.cutoff) / hz)))));
        if ((fr.kinds == 1 && from >= 4) || (fr.kinds == 4 && from <= -3)) return 0;
        return fr.kinds << 12 | (fr.resonance >> 2) << 8 | static_cast<int>(fr.cutoff >> 8) << 4 | (from + 4);
    }

    struct Cell
    {
        int period = 0, sample = 0, effect = 0, param = 0;
        int volume = -1;   // the volume column's loudness, 0 to 64; -1 none
    };

    int periodOf(int index) { return static_cast<int>(lround(428.0 * pow(2.0, -(std::max(-24, std::min(71, index)) - 24) / 12.0))); }

    int wrong(const std::string& why)
    {
        fprintf(stderr, "%s\ncook music --help says what can be asked.\n", why.c_str());
        return 2;
    }

    std::string json(const std::string& s)
    {
        std::string o;
        for (char ch : s)
        {
            if (ch == '"' || ch == '\\') o += '\\';
            if (static_cast<unsigned char>(ch) >= 32) o += ch;
        }
        return o;
    }

    bool readFile(const std::string& path, Bytes& out)
    {
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary | std::ios::ate);
        if (!in) return false;
        out.resize(static_cast<size_t>(in.tellg()));
        in.seekg(0);
        return out.empty() || static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size())));
    }
}

int musicImportSid(int argc, char** argv)
{
    std::string from, to;
    bool info = false;
    int tune = 0, framesPerRow = 0;
    double seconds = 180;
    bool secondsSaid = false, lengths = false;
    for (int i = 0; i < argc; i++)
    {
        const std::string a = argv[i];
        if (a == "--info") info = true;
        else if (a == "--lengths") lengths = true;
        else if (a == "--tune" && i + 1 < argc) tune = atoi(argv[++i]);
        else if (a == "--seconds" && i + 1 < argc)
        {
            seconds = atof(argv[++i]);
            secondsSaid = true;
            if (seconds <= 0 || seconds > 600) return wrong("--seconds wants more than 0 and at most 600");
        }
        else if (a == "--speed" && i + 1 < argc)
        {
            framesPerRow = atoi(argv[++i]);
            if (framesPerRow < 1 || framesPerRow > 31) return wrong("--speed wants frames a row, 1 to 31");
        }
        else if (a.size() > 1 && a[0] == '-') return wrong(a + " isn't an option for a SID tune");
        else if (from.empty()) from = a;
        else if (to.empty()) to = a;
        else return wrong("\"" + a + "\" is one too many");
    }
    if (from.empty() || (to.empty() && !info)) return wrong("say the SID tune, and the MOD to make");
    Bytes file;
    if (!readFile(from, file))
    {
        fprintf(stderr, "can't read %s\n", from.c_str());
        return 1;
    }
    Sid s;
    std::string why;
    if (!readSid(file, s, why))
    {
        fprintf(stderr, "%s: %s\n", from.c_str(), why.c_str());
        return 1;
    }
    // How long a tune is: to where it comes round, or where it ends; 0 if it plays on, changing, as long as it is followed.
    struct Length
    {
        double seconds = 0, from = 0;   // to its end, or its round's; where its round begins
        bool comesRound = false;
    };
    const auto lengthOf = [&](const std::vector<Frame>& frames, double rate, Round& round) {
        Length l;
        round = roundOf(frames, rate);
        if (round.length)
        {
            l.comesRound = true;
            l.seconds = static_cast<double>(round.from + round.length) / rate;
            l.from = static_cast<double>(round.from) / rate;
            return l;
        }
        // Ended: its last note's start, and its sound let go, a while before the end of what was followed.
        size_t lastNote = 0;
        for (size_t f = 0; f < frames.size(); f++)
            for (const Voice& v : frames[f].voice)
                if (v.triggered && (v.control & 0xF0)) lastNote = f;
        if (lastNote + static_cast<size_t>(30 * rate) < frames.size()) l.seconds = static_cast<double>(lastNote) / rate + 2;
        return l;
    };
    if (info)
    {
        printf("{\"kind\":\"%s\",\"name\":\"%s\",\"author\":\"%s\",\"released\":\"%s\",\"songs\":%d,\"start\":%d,\"clock\":\"%s\"}\n", s.rsid ? "RSID" : "PSID",
               json(s.name).c_str(), json(s.author).c_str(), json(s.released).c_str(), s.songs, s.start, s.ntsc ? "NTSC" : "PAL");
        for (int t = 1; t <= s.songs; t++)
        {
            const bool cia = (s.speed >> std::min(t - 1, 31)) & 1;
            printf("{\"tune\":%d,\"main\":%s,\"timing\":\"%s\"", t, t == s.start ? "true" : "false", cia || s.rsid ? "timer" : "screen");
            std::vector<Frame> frames;
            double rate = 50;
            Round round;
            if (lengths && record(s, t, static_cast<int>(kLongest * 60), frames, rate, why))
            {
                frames.resize(std::min(frames.size(), static_cast<size_t>(kLongest * rate)));
                const Length l = lengthOf(frames, rate, round);
                if (l.comesRound) printf(",\"seconds\":%.1f,\"round\":%.1f", l.seconds, l.from);
                else if (l.seconds > 0) printf(",\"seconds\":%.1f", l.seconds);
                else printf(",\"seconds\":null");
            }
            printf("}\n");
            fflush(stdout);
        }
        return 0;
    }
    if (tune == 0) tune = s.start;
    gFor8580 = s.for8580;
    if (tune < 1 || tune > s.songs) return wrong("the tune is from 1 to " + std::to_string(s.songs));

    // Played, frame by frame.
    std::vector<Frame> frames;
    double rate = 50;
    if (!record(s, tune, static_cast<int>(kLongest * 60), frames, rate, why))
    {
        fprintf(stderr, "%s: %s\n", from.c_str(), why.c_str());
        return 1;
    }
    frames.resize(std::min(frames.size(), static_cast<size_t>(kLongest * rate)));
    // As far as it comes round, if it does within the seconds said, and its round then played over and over; or so
    // many seconds of it.
    Round round;
    const Length tuneLength = lengthOf(frames, rate, round);
    if (round.length && (!secondsSaid || tuneLength.seconds <= seconds + 0.01)) frames.resize(round.from + round.length);
    else
    {
        round = {};
        frames.resize(static_cast<size_t>(std::min<double>(static_cast<double>(frames.size()), seconds * rate)));
    }
    const double ms = 1000.0 / rate;

    // Each voice's notes: where its gate comes on, and its envelope's loudness each frame.
    std::vector<std::vector<double>> loud(3, std::vector<double>(frames.size()));
    std::vector<int> starts;
    size_t last = 0;
    for (int v = 0; v < 3; v++)
    {
        Envelope e;
        bool was = false;
        for (size_t f = 0; f < frames.size(); f++)
        {
            const Voice& vo = frames[f].voice[v];
            loud[static_cast<size_t>(v)][f] = e.step(vo, ms) * frames[f].volume / 15.0 * (vo.muted ? 0 : 1);
            const bool on = (vo.control & 1) && !(vo.control & 8) && !vo.muted;
            if (on && (!was || vo.triggered)) starts.push_back(static_cast<int>(f));
            was = on;
            if (loud[static_cast<size_t>(v)][f] > 0.01 && soundOf(vo) >= 0) last = std::max(last, f);
        }
    }
    if (starts.empty())
    {
        fprintf(stderr, "%s: tune %d plays no notes in %.0f seconds\n", from.c_str(), tune, seconds);
        return 1;
    }
    if (!round.length) frames.resize(std::min(frames.size(), last + static_cast<size_t>(rate)));   // a second after the last sound

    // Frames a row: the most that the notes' starts keep to, so that each falls on a row.
    int offset = 0;
    if (framesPerRow == 0)
    {
        framesPerRow = 1;
        for (int k = 8; k >= 2 && framesPerRow == 1; k--)
            for (int o = 0; o < k; o++)
            {
                const long on = static_cast<long>(std::count_if(starts.begin(), starts.end(), [&](int f) { return (f - o) % k == 0; }));
                if (on >= static_cast<long>(starts.size()) * 9 / 10)
                {
                    framesPerRow = k;
                    offset = o;
                    break;
                }
            }
    }
    // Its round in rows: where it begins, and how many; and the pattern it begins at, after the start before it. One
    // too long for an XM's 256 patterns: so many seconds of it, as one that doesn't come round.
    long roundRow = 0, roundRows = 0, roundAt = 0;
    if (round.length)
    {
        roundRow = std::max(0L, std::lround((static_cast<double>(round.from) - offset) / framesPerRow));
        roundRows = std::max(1L, std::lround(static_cast<double>(round.length) / framesPerRow));
        roundAt = (roundRow + 63) / 64;
        if (roundAt * 64 + roundRows > 256 * 64)
        {
            round = {};
            frames.resize(static_cast<size_t>(std::min<double>(static_cast<double>(frames.size()), seconds * rate)));
        }
    }
    const long rows = static_cast<long>((frames.size() - static_cast<size_t>(offset) + static_cast<size_t>(framesPerRow) - 1) / static_cast<size_t>(framesPerRow));
    long patterns = (rows + 63) / 64;
    if (round.length) patterns = std::max(patterns, (roundRow + roundRows + 63) / 64);
    bool cut = false;
    if (patterns > 256)
    {
        patterns = 256;
        cut = true;
    }

    // How far the tune's notes sit from the semitones, as its own table of frequencies has them (some a third of a
    // semitone sharp or flat): found from all it plays, where they agree, and taken away, so that each is its note, not
    // the one beside it, as it wobbles.
    const auto raw = [&](unsigned freq) { return 69 + 12 * log2(std::max(1e-9, hertzOf(freq, s.ntsc)) / 440.0); };
    double sx = 0, sy = 0;
    long heardNotes = 0;
    for (const Frame& fr : frames)
        for (const Voice& vo : fr.voice)
            if ((vo.control & 1) && vo.freq && soundOf(vo) > 0)
            {
                sx += cos(6.2831853 * raw(vo.freq));
                sy += sin(6.2831853 * raw(vo.freq));
                heardNotes++;
            }
    const double agree = heardNotes ? sqrt(sx * sx + sy * sy) / static_cast<double>(heardNotes) : 0;
    const double tuning = agree >= 0.4 ? atan2(sy, sx) / 6.2831853 : 0;
    const auto semitones = [&](unsigned freq) { return raw(freq) - tuning; };

    // The notes' range, made to fit an XM's eight octaves (MIDI's 12 to 107): the waves made an octave or two longer
    // where it goes low, so their notes sit higher; whichever leaves out fewest of its tuned notes (noise has none).
    std::vector<int> tuned;
    for (const Frame& fr : frames)
        for (const Voice& vo : fr.voice)
            if ((vo.control & 1) && vo.freq && soundOf(vo) > 0) tuned.push_back(static_cast<int>(lround(semitones(vo.freq))));
    int octaves = 0;
    long fewest = -1;
    for (int o = 0; o <= 2; o++)
    {
        const long out = static_cast<long>(std::count_if(tuned.begin(), tuned.end(), [&](int n) { return n + 12 * o < 12 || n + 12 * o > 107; }));
        if (fewest < 0 || out < fewest)
        {
            fewest = out;
            octaves = o;
        }
    }

    struct Sample
    {
        std::vector<signed char> data;
        size_t loopStart = 0, loopLength = 2;
        std::string name;
        int relative = 0;   // semitones up it plays: made at 2, 4 or 8 times the rate, 12, 24 or 36
    };
    std::vector<Sample> made_samples;
    const int channels = 4;
    std::vector<Cell> cells(static_cast<size_t>(patterns * 64 * channels));
    const auto at = [&](long row, int ch) -> Cell& { return cells[static_cast<size_t>(row * channels + ch)]; };
    const long lastRow = std::min(rows, patterns * 64);
    long notes = 0;
    size_t found = 0, playedCount = 0;   // instruments found, notes, and those played by their own
    long exact = 0;
    // Instruments, as the tune's own player makes them: a note's first frames, each its wave, its pitch from the note's
    // and its pulse's width, then what it settles to, held, or a few frames over and over (a chord played by the
    // instrument). Each made a sample, played at the note's pitch; notes whose frames go alike, one.
    const double shift = -36 + 12 * octaves;   // a MIDI note to a MOD's, C-0 its 0
    const auto pitchOf = [&](const Voice& vo) { return semitones(vo.freq) + shift; };
    struct Step
    {
        int sound = -1;      // as soundOf
        double offset = 0;   // semitones from the note's own, to the half
        int filter = 0;      // through the filter: its kinds, resonance, and cutoff from the note's pitch; 0 if not
        bool operator==(const Step& o) const { return sound == o.sound && offset == o.offset && filter == o.filter; }
    };
    struct Played
    {
        int voice = 0;
        size_t from = 0, to = 0;   // its frames, from its gate on
        int pitch = 0;             // where it settles, a MOD note
        size_t attack = 0, loop = 1;   // frames: those first, then those over and over
        std::string signature;
        int instrument = 0;
        bool drum = false;         // noise, or sync or ring, in its first frames: its frames made a sample of their own
        int sound = -1;            // a plain note's wave
        int filter = 0;            // and its filter, as filterOf: a sample of its wave through it
        double cutoff = 0;         // the filter's cutoff from the note's pitch, times over
        u8 kinds = 0, resonance = 0;
    };
    std::vector<Played> played;
    const size_t most = 24;   // frames of a note looked at for its instrument: half a second
    const size_t kSwept = 400;   // and of one through the filter as it sweeps: eight seconds
    for (int v = 0; v < 3; v++)
    {
        bool was = false;
        size_t noteFrom = 0;
        bool open = false;
        const auto close = [&](size_t to) {
            if (!open) return;
            open = false;
            Played n;
            n.voice = v;
            n.from = noteFrom;
            n.to = to;
            // Its pitch: the one it is at most, the lowest of those (a chord's root), of its tuned frames.
            std::vector<int> heard;
            for (size_t f = noteFrom; f < to; f++)
                if (frames[f].voice[v].freq && soundOf(frames[f].voice[v]) > 0) heard.push_back(static_cast<int>(lround(pitchOf(frames[f].voice[v]))));
            if (heard.empty()) heard.push_back(static_cast<int>(lround(pitchOf(frames[noteFrom].voice[v]))));
            std::sort(heard.begin(), heard.end());
            int best = heard[0], run = 0, longest = 0;
            for (size_t k = 0; k < heard.size(); k++)
            {
                run = k > 0 && heard[k] == heard[k - 1] ? run + 1 : 1;
                if (run > longest) { longest = run; best = heard[k]; }
            }
            // Begun on one pitch and held there a row or more, then moving to another (a glide down to where it
            // stays): begun where it begins, slid to the other on the rows.
            {
                size_t f = noteFrom;
                while (f < to && !(frames[f].voice[v].freq && soundOf(frames[f].voice[v]) > 0)) f++;
                if (f < to)
                {
                    const int first = static_cast<int>(lround(pitchOf(frames[f].voice[v])));
                    size_t held = 0;
                    while (f + held < to && frames[f + held].voice[v].freq && lround(pitchOf(frames[f + held].voice[v])) == first) held++;
                    if (held >= static_cast<size_t>(framesPerRow)) best = first;
                }
            }
            n.pitch = best;
            // A plain note: a wave, held. A drum, or a sound like one: what its first frames do, as a sample.
            for (size_t f = noteFrom; f < std::min(to, noteFrom + 8); f++)
                n.drum = n.drum || soundOf(frames[f].voice[v]) == 0 || (frames[f].voice[v].control & 2) ||
                         ((frames[f].voice[v].control & 0x14) == 0x14 && soundOf(frames[f].voice[v]) > 0);   // a ringed triangle, or pulse with one
            // Going where an XM's notes can't (a dive far down, or up past its highest): sampled, the dive in it.
            for (size_t f = noteFrom; f < std::min(to, noteFrom + most); f++)
                if (frames[f].voice[v].freq && soundOf(frames[f].voice[v]) > 0)
                {
                    const double q = pitchOf(frames[f].voice[v]);
                    n.drum = n.drum || q < -24.5 || q > 71.5;
                }
            // Through the filter as it sweeps: sampled too, all of it, so that its sweep is heard.
            unsigned lowest = 2047, highest = 0;
            bool through = false;
            for (size_t f = noteFrom; f < std::min(to, noteFrom + kSwept); f++)
                if (filterOf(frames[f], v, frames[f].voice[v]))
                {
                    through = true;
                    lowest = std::min(lowest, frames[f].cutoff);
                    highest = std::max(highest, frames[f].cutoff);
                }
            const bool swept = through && highest - lowest >= 96;
            n.drum = n.drum || swept;
            if (!n.drum)
            {
                for (size_t f = noteFrom; f < to && n.sound < 0; f++) n.sound = soundOf(frames[f].voice[v]);
                n.attack = 0;
                n.loop = 1;
                n.signature = "plain " + std::to_string(n.sound);
                // Through the filter: as it is where the note begins (its sweeps, after, not carried over).
                for (size_t f = noteFrom; f < std::min(to, noteFrom + 8) && !n.filter; f++)
                    if (soundOf(frames[f].voice[v]) > 0 && (n.filter = filterOf(frames[f], v, frames[f].voice[v])) != 0)
                    {
                        n.cutoff = cutoffHz(frames[f].cutoff) / std::max(1.0, hertzOf(frames[f].voice[v].freq, s.ntsc));
                        n.kinds = frames[f].kinds;
                        n.resonance = frames[f].resonance;
                        n.signature += " filter " + std::to_string(n.filter);
                    }
                played.push_back(n);
                return;
            }
            // Its steps: each frame's sound and pitch noteFrom the note's.
            std::vector<Step> steps;
            for (size_t f = noteFrom; f < std::min(to, noteFrom + (swept ? kSwept : most)); f++)
            {
                const Voice& vo = frames[f].voice[v];
                // Noise's pitch is its own, not the note's; a tuned wave's, from the note's, to the semitone.
                const int sound = soundOf(vo);
                double offset = vo.freq && sound > 0 ? std::round(pitchOf(vo) - best) : 0;
                // Synced, or a triangle ringed: what it sounds is also the pitch of the voice before it, from its own
                // (a ring does nothing to another wave, so that note is the same at whatever the other plays).
                const Voice& source = frames[f].voice[(v + 2) % 3];
                if (((vo.control & 2) || (vo.control & 0x14) == 0x14) && source.freq && vo.freq) offset += 1000 * std::round(pitchOf(source) - pitchOf(vo));
                const bool withTriangle = sound > 0 && sound <= 5 && (vo.control & 0x10);   // told apart by its sound
                // Swept: the filter's kinds only, its sweep going on from note to note as the tune's own does, so
                // that the notes share a sample whatever part of the sweep they began at (it is heard in each).
                const int filter = filterOf(frames[f], v, vo);
                steps.push_back({ withTriangle ? sound + 8 : sound, offset, filter });
            }
            // What it comes to: the fewest last frames that go over again before them.
            // What it comes to: the fewest last frames that go over again, a chord heard through sync or ring (the
            // voice before it playing one) among them; held, one.
            // Frames alike by their sound and pitch: a filter sweeping through a chord doesn't stop it going over.
            const auto alike = [](const Step& x, const Step& y) { return x.sound == y.sound && x.offset == y.offset; };
            size_t loop = 1;
            for (size_t p = 1; p <= 4 && steps.size() >= 2 * p; p++)
                if (std::equal(steps.end() - static_cast<long>(p), steps.end(), steps.end() - static_cast<long>(2 * p), alike))
                {
                    loop = p;
                    break;
                }
            size_t attack = steps.size() - loop;
            // Back to where the going over begins; a note through a sweeping filter keeps all its frames, the sweep
            // in them.
            if (!swept)
                while (attack >= loop && std::equal(steps.begin() + static_cast<long>(attack - loop), steps.begin() + static_cast<long>(attack), steps.begin() + static_cast<long>(attack), alike)) attack -= loop;
            n.attack = attack;
            n.loop = loop;
            for (size_t k = 0; k < attack + loop && k < steps.size(); k++)
            {
                char part[32];
                snprintf(part, sizeof(part), "%d:%.1f/%d%s", steps[k].sound, steps[k].offset, steps[k].filter, k + 1 == attack ? "|" : ",");
                n.signature += part;
            }
            played.push_back(n);
        };
        for (size_t f = 0; f < frames.size(); f++)
        {
            const Voice& vo = frames[f].voice[v];
            const bool on = (vo.control & 1) && !(vo.control & 8);
            if (on && (!was || vo.triggered))
            {
                close(f);
                noteFrom = f;
                open = !vo.muted && (soundOf(vo) >= 0 || vo.freq);
            }
            was = on;
        }
        close(frames.size());
    }
    std::sort(played.begin(), played.end(), [](const Played& x, const Played& y) { return x.from < y.from || (x.from == y.from && x.voice < y.voice); });

    // The instruments: those heard most first (how long their notes sound, all told, up to half a second
    // each), 128 at most (an XM's); a note whose instrument is left out, the one of them most like it.
    std::vector<std::pair<std::string, long>> counts;
    for (const Played& n : played)
    {
        const long heard = static_cast<long>(std::min<size_t>(n.to - n.from, most));
        auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first == n.signature; });
        if (it == counts.end()) counts.push_back({ n.signature, heard });
        else it->second += heard;
    }
    std::stable_sort(counts.begin(), counts.end(), [](const auto& x, const auto& y) { return x.second > y.second; });
    found = counts.size();
    if (counts.size() > 128) counts.resize(128);
    for (const Played& n : played)
        if (std::any_of(counts.begin(), counts.end(), [&](const auto& c) { return c.first == n.signature; })) exact++;
    playedCount = played.size();
    std::vector<const Played*> made;   // the first note of each instrument, to make it from
    for (Played& n : played)
    {
        auto it = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first == n.signature; });
        if (it != counts.end())
        {
            n.instrument = static_cast<int>(it - counts.begin()) + 1;
            if (static_cast<int>(made.size()) < n.instrument) made.resize(static_cast<size_t>(n.instrument), nullptr);
            if (!made[static_cast<size_t>(n.instrument - 1)]) made[static_cast<size_t>(n.instrument - 1)] = &n;
            continue;
        }
        // Left out: the instrument whose frames are most like its own, step by step.
        const auto parts = [](const std::string& sig) {
            std::vector<std::string> out;
            size_t at = 0;
            while (at < sig.size())
            {
                const size_t end = sig.find_first_of("|,", at);
                out.push_back(sig.substr(at, end - at));
                at = end == std::string::npos ? sig.size() : end + 1;
            }
            return out;
        };
        const std::vector<std::string> mine = parts(n.signature);
        // A sampled one: a plain one of the wave it mostly is, if there is one, its pitch's moves then on the rows
        // (a drum of other sounds would be further from it than that).
        if (n.drum)
        {
            int heardOf[8] = {};
            for (const std::string& part : mine)
            {
                const int sound = atoi(part.c_str()) % 8;
                if (sound > 0) heardOf[sound]++;
            }
            const int mostly = static_cast<int>(std::max_element(heardOf + 1, heardOf + 8) - heardOf);
            if (heardOf[mostly] * 2 >= static_cast<int>(mine.size()))
            {
                const std::string plain = "plain " + std::to_string(mostly);
                const auto kept = std::find_if(counts.begin(), counts.end(), [&](const auto& c) { return c.first.compare(0, plain.size(), plain) == 0; });
                if (kept != counts.end())
                {
                    n.instrument = static_cast<int>(kept - counts.begin()) + 1;
                    n.drum = false;
                    continue;
                }
            }
        }
        double bestScore = -1;
        n.instrument = 1;
        for (size_t k = 0; k < counts.size(); k++)
        {
            // Frame by frame: the same wave above all (a ringed or synced one, whatever the voice before plays),
            // then the same pitch and filter too.
            const std::vector<std::string> theirs = parts(counts[k].first);
            const auto wave = [](const std::string& part) { return part.substr(0, part.find(':')); };
            double same = 0;
            for (size_t i = 0; i < std::min(mine.size(), theirs.size()); i++) same += (wave(mine[i]) == wave(theirs[i]) ? 0.7 : 0) + (mine[i] == theirs[i] ? 0.3 : 0);
            const double score = same / static_cast<double>(std::max(mine.size(), theirs.size()))
                               + (!mine.empty() && !theirs.empty() && wave(mine.back()) == wave(theirs.back()) ? 0.5 : 0);
            if (score > bestScore)
            {
                bestScore = score;
                n.instrument = static_cast<int>(k) + 1;
            }
        }
    }

    // Each instrument as a sample: its first note's frames, one after another, at the rate the MOD plays C-2 (8363 a
    // second, a wave of 32 samples C-2, or longer, an octave or two lower, as the notes were moved), then those it goes
    // over looped.
    const double base = 8363.0 / (32 << octaves);   // the hertz of C-2
    unsigned noise = 0x7FFFF8;
    static const char* const shortNames[] = { "noise", "p6", "p12", "p25", "p37", "p50", "saw", "tri" };
    // How many times over a sample is made, so that it holds what its note sounds up to 14 kHz or so (a filter's
    // cutoff, noise's top), played that many octaves up to be at its pitch: 1, 2, 4 or 8.
    const auto upFor = [&](int pitch) {
        const double at = 8363.0 * pow(2.0, (std::max(-24, std::min(71, pitch)) - 24) / 12.0);
        return std::max(0, std::min(3, static_cast<int>(std::ceil(log2(28000.0 / at)))));
    };
    for (const Played* n : made)
    {
        Sample smp;
        if (!n->drum)
        {
            const int up = n->filter && n->sound > 0 ? upFor(n->pitch) : 0;
            smp.relative = 12 * up;
            smp.data = sampleOf(std::max(0, n->sound), n->sound <= 0 ? 0 : octaves + up);
            smp.loopStart = 0;
            smp.loopLength = smp.data.size() & ~static_cast<size_t>(1);
            smp.name = n->sound >= 0 ? kSoundNames[n->sound] : "silence";
            if (n->filter && n->sound > 0)
            {
                // Its waves through the filter, over and over till it has settled, then as they come out: the
                // cutoff as many times the note's pitch as it was, a wave being so many samples.
                const double wave = static_cast<double>(32 << (octaves + up));
                const double cutoffTune = 2 * sin(3.14159265 * std::min(0.2, n->cutoff / wave));
                const double damp = 1 / (0.707 * pow(2.0, n->resonance / 8.0));
                double low = 0, band = 0;
                std::vector<double> out(smp.data.size());
                for (int pass = 0; pass < 8; pass++)
                    for (size_t k = 0; k < smp.data.size(); k++)
                    {
                        low += cutoffTune * band;
                        const double high = smp.data[k] / 127.0 - low - damp * band;
                        band += cutoffTune * high;
                        out[k] = asChipFilters(smp.data[k] / 127.0, ((n->kinds & 1) ? low : 0) + ((n->kinds & 2) ? band : 0) + ((n->kinds & 4) ? high : 0), n->kinds);
                    }
                for (size_t k = 0; k < out.size(); k++) smp.data[k] = static_cast<signed char>(lround(std::max(-1.0, std::min(1.0, out[k])) * 127));
                smp.name += n->kinds & 1 ? " lp" : n->kinds & 2 ? " bp" : " hp";
            }
            made_samples.push_back(smp);
            continue;
        }
        double sourcePhase = 0;
        double low = 0, band = 0;   // the filter's
        const int up = upFor(n->pitch);
        const double over = static_cast<double>(1 << up), c2 = 8363.0 * over;   // made so many times over, and C-2's rate so
        smp.relative = 12 * up;
        const double playedAt = c2 * pow(2.0, (std::max(-24, std::min(71, n->pitch)) - 24) / 12.0);   // samples a second, at its note
        bool filtered = false;
        const auto render = [&](size_t f, size_t count, double& phase, std::vector<signed char>& into, double hzFor = 0, double sourceFor = 0) {
            const Voice& vo = frames[f].voice[n->voice];
            // Through the filter (a state variable one): its cutoff as the sample plays, its resonance a Q of 0.7 to 2.6.
            const Frame& fr = frames[f];
            // A low pass above what the sample can hold lets all of it by.
            const double norm = cutoffHz(fr.cutoff) / playedAt;
            const bool through = ((fr.route >> n->voice) & 1) && fr.kinds && !(fr.kinds == 1 && norm >= 0.2);
            filtered = filtered || through;
            const double tune = 2 * sin(3.14159265 * std::min(0.2, norm));
            const double damp = 1 / (0.707 * pow(2.0, fr.resonance / 8.0));
            const Voice& source = frames[f].voice[(n->voice + 2) % 3];
            const int sound = soundOf(vo);
            // A pulse with a triangle: as the SID mixes them, narrow peaks where the triangle (ringed, if it is) is
            // near its top, while the pulse is high; so a ring moves them half a wave as the voice before turns over.
            const bool peaks = sound > 0 && sound <= 5 && (vo.control & 0x10);
            const double hz = hzFor > 0 ? hzFor : vo.freq ? base * pow(2.0, (pitchOf(vo) - n->pitch) / 12.0) : base;
            const double sourceHz = sourceFor > 0 ? sourceFor : source.freq ? base * pow(2.0, (pitchOf(source) - n->pitch) / 12.0) : 0;
            const bool sync = hzFor == 0 && (vo.control & 2), ring = hzFor == 0 && (vo.control & 4);
            static const double widths[] = { 0, 0.0625, 0.125, 0.25, 0.375, 0.5 };
            for (size_t k = 0; k < count; k++)
            {
                // Synced: begun again as the voice before comes round (so a held one's loop, whole waves of that
                // voice from the start of one, joins).
                sourcePhase += sourceHz / c2;
                const bool wrapped = sourcePhase >= 1;
                sourcePhase -= floor(sourcePhase);
                if (sync && wrapped) phase = floor(phase);
                const double was = phase;
                phase += hz / c2;
                const double ph = phase - floor(phase);
                double out = 0;
                if (sound == 0)
                {
                    if (floor(phase * 16) != floor(was * 16)) noise = noise * 1103515245u + 12345u;   // sixteen a wave, as reSID
                    out = (static_cast<int>(noise >> 24 & 0xFF) - 128) / 128.0 * 0.6;
                }
                else if (peaks)
                {
                    double tri = ph < 0.5 ? 2 * ph : 2 - 2 * ph;
                    if (ring && sourcePhase >= 0.5) tri = 1 - tri;
                    out = ph >= vo.pulse / 4096.0 && tri > 0.85 ? -0.8 + 1.6 * (tri - 0.85) / 0.15 : -0.8;
                }
                else if (sound > 0 && sound <= 5) out = ph < widths[sound] ? 0.8 : -0.8;
                else if (sound == 6) out = (2 * ph - 1) * 0.8;
                else if (sound == 7) out = (1 - 4 * fabs(ph - 0.5)) * 0.8 * (ring && sourcePhase >= 0.5 ? -1 : 1);
                if (through)
                {
                    low += tune * band;
                    const double high = out - low - damp * band;
                    band += tune * high;
                    out = asChipFilters(out, ((fr.kinds & 1) ? low : 0) + ((fr.kinds & 2) ? band : 0) + ((fr.kinds & 4) ? high : 0), fr.kinds);
                    out = std::max(-1.0, std::min(1.0, out));
                }
                into.push_back(static_cast<signed char>(lround(out * 127)));
            }
        };
        // A frame as long as it is when played: the sample goes faster or slower with the note it is played at (its
        // C-2 at 8363 a second), so its frames are as many samples as that note plays in one.
        const double perFrame = playedAt / rate;
        double phase = 0, when = 0;
        for (size_t k = 0; k < n->attack; k++)
        {
            const size_t count = static_cast<size_t>(lround(when + perFrame) - lround(when));
            render(n->from + k, count, phase, smp.data);
            when += perFrame;
        }
        if (smp.data.size() & 1) smp.data.push_back(smp.data.back());
        smp.loopStart = smp.data.size();
        const size_t settled = n->from + n->attack;
        const int settleSound = settled < frames.size() ? soundOf(frames[settled].voice[n->voice]) : -1;
        const Voice& comesTo = frames[std::min(settled, frames.size() - 1)].voice[n->voice];
        const Voice& lastSource = frames[std::min(settled, frames.size() - 1)].voice[(n->voice + 2) % 3];
        if (n->loop == 1 && settleSound > 0 && (comesTo.control & 6) && lastSource.freq)
        {
            // Held synced or ringed: whole waves of the voice before it, as it begins this one again with each of its
            // own (its pitch the one heard), so the loop joins.
            const double sourceHz = base * pow(2.0, (pitchOf(lastSource) - n->pitch) / 12.0);
            const int cycles = std::max(1, static_cast<int>(std::ceil(256 * sourceHz / 8363.0)));
            const size_t length = std::max<size_t>(2, static_cast<size_t>(std::round(cycles * c2 / sourceHz)) & ~static_cast<size_t>(1));
            phase = 0;
            sourcePhase = 0;
            render(std::min(settled, frames.size() - 1), length, phase, smp.data, 0, cycles * c2 / static_cast<double>(length));
        }
        else if (n->loop == 1 && settleSound > 0)
        {
            // Held: whole waves of what it comes to, from the start of one, so the loop joins without a click (its
            // pitch moved a hair, so that they fit).
            const Voice& vo = frames[std::min(settled, frames.size() - 1)].voice[n->voice];
            const double hz = vo.freq ? base * pow(2.0, (pitchOf(vo) - n->pitch) / 12.0) : base;
            size_t length = 0;
            double fitted = hz, error = 1e9;
            for (int cycles = 1; cycles <= 64; cycles++)
            {
                const double want = cycles * c2 / hz;
                if (want < 256 * over || want > 4096 * over) continue;
                const double off = fabs(want - std::round(want)) / want;
                if (off < error)
                {
                    error = off;
                    length = static_cast<size_t>(std::round(want)) & ~static_cast<size_t>(1);
                    fitted = cycles * c2 / static_cast<double>(length);
                }
            }
            if (length == 0) length = static_cast<size_t>(512 * over);
            phase = 0;
            if (filtered)
            {
                std::vector<signed char> settling;
                while (settling.size() < 2048) render(std::min(settled, frames.size() - 1), length, phase, settling, fitted);
            }
            render(std::min(settled, frames.size() - 1), length, phase, smp.data, fitted);
        }
        else if (n->loop == 1 && settleSound == 0)
        {
            render(settled, static_cast<size_t>(4096 * over), phase, smp.data);
        }
        else
        {
            for (size_t k = 0; k < n->loop && n->from + n->attack + k < frames.size(); k++)
            {
                const size_t count = static_cast<size_t>(lround(when + perFrame) - lround(when));
                render(n->from + n->attack + k, count, phase, smp.data);
                when += perFrame;
            }
        }
        if (smp.data.size() & 1) smp.data.push_back(smp.data.back());
        smp.loopLength = smp.data.size() - smp.loopStart;
        if (smp.data.size() > 2000000)   // two million: an XM has room for more, but a game's memory
        {
            smp.data.resize(2000000);
            smp.loopStart = std::min(smp.loopStart, smp.data.size() - 2);
            smp.loopLength = smp.data.size() - smp.loopStart;
        }
        // Named for what it is: its sounds, in turn, and a chord if it plays one.
        std::string name;
        int lastSound = -2;
        for (size_t k = 0; k < n->attack + n->loop && name.size() < 18; k++)
        {
            const int sound = n->from + k < frames.size() ? soundOf(frames[n->from + k].voice[n->voice]) : -1;
            if (sound == lastSound || sound < 0) continue;
            if (!name.empty()) name += ">";
            name += shortNames[sound];
            if (sound > 0 && sound <= 5 && (frames[n->from + k].voice[n->voice].control & 0x10)) name += "+tri";
            if (frames[n->from + k].voice[n->voice].control & 6) name += (frames[n->from + k].voice[n->voice].control & 4) ? " ring" : " sync";
            if (const int fk = filterOf(frames[n->from + k], n->voice, frames[n->from + k].voice[n->voice]) >> 12) name += fk & 1 ? " lp" : fk & 2 ? " bp" : " hp";
            lastSound = sound;
        }
        if (n->loop > 1) name += " chord";
        smp.name = name.substr(0, 22);
        made_samples.push_back(smp);
    }

    // Instruments near enough the same, one: the same sounds in turn, as long (a twentieth either way), looping at
    // much the same place, and going louder and softer, brighter and duller, alike through it (noise is random, so
    // their samples themselves can't be set side by side). The notes of one let go played by the one kept.
    size_t merged = 0;
    {
        // Each 256 samples: how loud, and how often it crosses the middle (how bright, or how high).
        const auto features = [](const Sample& x) {
            std::vector<std::pair<double, double>> out;
            for (size_t at = 0; at + 256 <= x.data.size(); at += 256)
            {
                double sum = 0;
                int crossings = 0;
                for (size_t k = at; k < at + 256; k++)
                {
                    sum += static_cast<double>(x.data[k]) * x.data[k];
                    if (k > at && (x.data[k] < 0) != (x.data[k - 1] < 0)) crossings++;
                }
                out.push_back({ sqrt(sum / 256), crossings / 256.0 });
            }
            return out;
        };
        std::vector<std::vector<std::pair<double, double>>> each;
        for (const Sample& x : made_samples) each.push_back(features(x));
        const auto alike = [&](size_t a, size_t b) {
            const Sample &x = made_samples[a], &y = made_samples[b];
            if (x.name != y.name || x.relative != y.relative || x.data.empty() || y.data.empty()) return false;
            const double longer = static_cast<double>(std::max(x.data.size(), y.data.size()));
            if (fabs(static_cast<double>(x.data.size()) - static_cast<double>(y.data.size())) > longer / 20) return false;
            if (fabs(static_cast<double>(x.loopStart) - static_cast<double>(y.loopStart)) > longer / 20) return false;
            const auto &fx = each[a], &fy = each[b];
            const size_t n = std::min(fx.size(), fy.size());
            if (n < 2) return x.data == y.data;
            double mx = 0, my = 0, crossings = 0;
            for (size_t k = 0; k < n; k++)
            {
                mx += fx[k].first;
                my += fy[k].first;
                crossings += fabs(fx[k].second - fy[k].second);
            }
            mx /= static_cast<double>(n);
            my /= static_cast<double>(n);
            double sxy = 0, sxx = 0, syy = 0;
            for (size_t k = 0; k < n; k++)
            {
                sxy += (fx[k].first - mx) * (fy[k].first - my);
                sxx += (fx[k].first - mx) * (fx[k].first - mx);
                syy += (fy[k].first - my) * (fy[k].first - my);
            }
            const double louder = sxx > 0 && syy > 0 ? sxy / sqrt(sxx * syy) : (sxx == syy ? 1 : 0);
            return louder >= 0.97 && crossings / static_cast<double>(n) <= 0.02 && fabs(mx - my) <= 0.1 * std::max(mx, my);
        };
        std::vector<size_t> into(made_samples.size());
        for (size_t k = 0; k < into.size(); k++) into[k] = k;
        for (size_t a = 0; a < into.size(); a++)
            if (into[a] == a)
                for (size_t b = a + 1; b < into.size(); b++)
                    if (into[b] == b && alike(a, b))
                    {
                        into[b] = a;
                        merged++;
                    }
        std::vector<int> number(made_samples.size());
        std::vector<Sample> kept;
        std::vector<const Played*> keptMade;
        for (size_t k = 0; k < into.size(); k++)
            if (into[k] == k)
            {
                kept.push_back(made_samples[k]);
                keptMade.push_back(made[k]);
                number[k] = static_cast<int>(kept.size());
            }
        for (size_t k = 0; k < into.size(); k++) number[k] = number[into[k]];
        for (Played& n : played)
            if (n.instrument >= 1 && n.instrument <= static_cast<int>(number.size())) n.instrument = number[static_cast<size_t>(n.instrument - 1)];
        made_samples = kept;
        made = keptMade;
    }

    // Names told apart: those alike in their sounds, by what else they do (the steps of pitch through the note, the
    // interval of the voice a ring or sync follows), and if that is no help, numbered.
    {
        const auto told = [&](size_t k) {
            const Played* n = made[k];
            std::string steps, follows;
            std::vector<int> seenSteps, seenFollows;
            size_t at = 0;
            const std::string& sig = n->signature;
            while (n->drum && at < sig.size())
            {
                const size_t end = sig.find_first_of("|,", at);
                const std::string part = sig.substr(at, end - at);
                const size_t colon = part.find(':'), slash = part.find('/');
                if (colon != std::string::npos)
                {
                    const double offset = atof(part.substr(colon + 1, slash - colon - 1).c_str());
                    const int follow = static_cast<int>(lround(offset / 1000)), own = static_cast<int>(lround(offset - 1000.0 * follow));
                    if (std::find(seenSteps.begin(), seenSteps.end(), own) == seenSteps.end()) seenSteps.push_back(own);
                    if (follow && std::find(seenFollows.begin(), seenFollows.end(), follow) == seenFollows.end()) seenFollows.push_back(follow);
                }
                at = end == std::string::npos ? sig.size() : end + 1;
            }
            // Three steps or fewer, each (a chord); more, from the lowest to the highest (a glide).
            const auto signed_ = [](int v) { return (v > 0 ? "+" : "") + std::to_string(v); };
            const auto say = [&](const std::vector<int>& v) {
                std::string out;
                if (v.size() <= 3)
                    for (int x : v) out += (out.empty() ? "" : ",") + signed_(x);
                else
                    out = signed_(*std::min_element(v.begin(), v.end())) + ".." + signed_(*std::max_element(v.begin(), v.end()));
                return out;
            };
            steps = seenSteps.size() > 1 ? say(seenSteps) : "";
            follows = seenFollows.empty() ? "" : "r" + say(seenFollows);
            return steps.empty() ? follows : steps;
        };
        // Each one's tail: its pitch's steps if it has some, else the interval its ring or sync follows; then, if still
        // alike, a number. The name cut to make room, its sounds still there to read.
        std::vector<std::string> bare, tail;
        for (const Sample& x : made_samples) bare.push_back(x.name);
        for (size_t k = 0; k < made_samples.size(); k++)
            tail.push_back(std::count(bare.begin(), bare.end(), bare[k]) > 1 ? told(k) : "");
        const auto named = [&](size_t k) {
            const std::string t = tail[k].substr(0, 12);
            std::string cut = t.empty() ? bare[k].substr(0, 22) : bare[k].substr(0, 22 - t.size() - 1);
            while (!cut.empty() && cut.back() == ' ') cut.pop_back();
            return t.empty() ? cut : cut + " " + t;
        };
        std::vector<std::string> first;
        for (size_t k = 0; k < made_samples.size(); k++) first.push_back(named(k));
        for (size_t k = 0; k < made_samples.size(); k++)
        {
            if (std::count(first.begin(), first.end(), first[k]) > 1)
            {
                const auto nth = std::count(first.begin(), first.begin() + static_cast<std::ptrdiff_t>(k), first[k]) + 1;
                tail[k] = (tail[k].empty() ? "#" : tail[k].substr(0, 8) + " #") + std::to_string(nth);
            }
            made_samples[k].name = named(k);
        }
    }

    // The rows: each note where it begins, its instrument, its pitch; after its first frames, its pitch where it
    // moves further than wobbling (a slide), at once, the note going on; and its loudness.
    const auto rowOf = [&](size_t f) { return f < static_cast<size_t>(offset) ? 0L : static_cast<long>((f - static_cast<size_t>(offset)) / static_cast<size_t>(framesPerRow)); };
    for (int v = 0; v < 3; v++)
    {
        int volume = -1;
        size_t next = 0;
        std::vector<const Played*> mine;
        for (const Played& n : played)
            if (n.voice == v) mine.push_back(&n);
        for (size_t k = 0; k < mine.size(); k++)
        {
            const Played& n = *mine[k];
            // The semitones its sample plays up (one made at so many times the rate): slides and vibratos go in the
            // periods it is heard at.
            const int up = n.instrument >= 1 && n.instrument <= static_cast<int>(made_samples.size()) ? made_samples[static_cast<size_t>(n.instrument - 1)].relative : 0;
            const long row = rowOf(n.from);
            if (row >= lastRow || static_cast<size_t>(row) < next) continue;   // two in a row: the first
            Cell& c = at(row, v);
            c.period = periodOf(n.pitch);
            c.sample = n.instrument;
            notes++;
            volume = -1;
            next = static_cast<size_t>(row) + 1;
            int pitch = n.pitch;
            const long end = std::min(lastRow, k + 1 < mine.size() ? rowOf(mine[k + 1]->from) : lastRow);
            for (long r = row; r < end; r++)
            {
                const size_t f0 = static_cast<size_t>(offset + r * framesPerRow), f1 = std::min(frames.size(), f0 + static_cast<size_t>(framesPerRow));
                Cell& cr = at(r, v);
                // A chord of one voice, in a plain note: an arpeggio, notes two or more semitones apart, the lowest first.
                bool chorded = false;
                if (!n.drum)
                {
                    std::vector<int> whole;
                    int heardFrames = 0;
                    for (size_t f = std::max(f0, n.from); f < f1 && f < n.to; f++)
                    {
                        const Voice& vo = frames[f].voice[v];
                        if (!vo.freq || soundOf(vo) <= 0) continue;
                        heardFrames++;
                        const double q = pitchOf(vo);
                        if (fabs(q - lround(q)) < 0.25) whole.push_back(static_cast<int>(lround(q)));
                    }
                    std::sort(whole.begin(), whole.end());
                    whole.erase(std::unique(whole.begin(), whole.end()), whole.end());
                    bool apart = whole.size() >= 2 && whole.size() <= 3 && heardFrames >= 2 && whole.back() - whole.front() < 16;
                    for (size_t i = 1; i < whole.size(); i++) apart = apart && whole[i] - whole[i - 1] >= 2;
                    if (apart)
                    {
                        chorded = true;
                        if (whole[0] != pitch && r > row)
                        {
                            pitch = whole[0];
                            cr.period = periodOf(pitch);
                            cr.effect = 3;
                            cr.param = 0xFF;
                        }
                        else if (whole[0] == pitch)
                        {
                            cr.effect = 0;
                            cr.param = (whole[1] - whole[0]) << 4 | (whole.size() >= 3 ? whole[2] - whole[0] : 0);
                        }
                    }
                }
                // A vibrato: its pitch going up and down about where it is, a while either side of the row, past its
                // first frames; as how far, and how many frames a time round. A sampled note's only once its sample is
                // held (its pitch's moves before then are in the sample).
                double vibratoBy = 0;
                int vibratoFrames = 0;
                if (r > row && !chorded && (!n.drum || (n.loop == 1 && f0 >= n.from + n.attack)))
                {
                    std::vector<double> q;
                    for (size_t f = std::max(n.from + n.attack, f0 > 16 ? f0 - 16 : 0); f < std::min(n.to, f1 + 16) && f < frames.size(); f++)
                        if (frames[f].voice[v].freq && soundOf(frames[f].voice[v]) > 0) q.push_back(pitchOf(frames[f].voice[v]));
                    // Only those about where the row is: a glide into it, or out, is no vibrato.
                    {
                        std::vector<double> here;
                        for (size_t f = f0; f < f1 && f < n.to; f++)
                            if (frames[f].voice[v].freq && soundOf(frames[f].voice[v]) > 0) here.push_back(pitchOf(frames[f].voice[v]));
                        if (!here.empty())
                        {
                            std::nth_element(here.begin(), here.begin() + static_cast<long>(here.size() / 2), here.end());
                            const double middle = here[here.size() / 2];
                            q.erase(std::remove_if(q.begin(), q.end(), [&](double x) { return fabs(x - middle) > 1.5; }), q.end());
                        }
                    }
                    std::vector<size_t> tops;
                    for (size_t i = 1; i + 1 < q.size(); i++)
                        if (q[i] > q[i - 1] && q[i] >= q[i + 1]) tops.push_back(i);
                    if (tops.size() >= 2)
                    {
                        const auto [lo, hi] = std::minmax_element(q.begin(), q.end());
                        vibratoBy = (*hi - *lo) / 2;
                        vibratoFrames = static_cast<int>(lround(static_cast<double>(tops.back() - tops.front()) / static_cast<double>(tops.size() - 1)));
                        if (vibratoBy < 0.12 || vibratoBy > 2.5 || vibratoFrames < 2 || vibratoFrames > 64) vibratoBy = 0;
                    }
                }
                // A slide, past its first frames, unless it plays a chord (on the rows, or in its sample, going over a
                // few frames): where it is, or, if it is a vibrato, where it goes up and down about.
                if (r > row && !chorded && n.loop == 1)
                {
                    double sum = 0, lowest = 1e9, highest = -1e9;
                    int count = 0;
                    for (size_t f = std::max(f0, n.from + n.attack); f < f1 && f < n.to; f++)
                        if (frames[f].voice[v].freq && soundOf(frames[f].voice[v]) > 0)
                        {
                            const double q = pitchOf(frames[f].voice[v]);
                            sum += q;
                            lowest = std::min(lowest, q);
                            highest = std::max(highest, q);
                            count++;
                        }
                    if (highest - lowest >= 1.5) count = 0;   // jumping about (a chord, a trill): no one pitch to slide to
                    // A vibrato's swing is no slide: only where the row is further off than it swings.
                    if (count && fabs(sum / count - pitch) > 0.6 + vibratoBy)
                    {
                        // Slid to, over the row, as it glides: at such a speed as to be there by the row's end.
                        const int was = periodOf(pitch + up);
                        pitch = static_cast<int>(lround(sum / count));
                        cr.period = periodOf(pitch);
                        cr.effect = 3;
                        cr.param = std::max(1, std::min(255, (abs(periodOf(pitch + up) - was) + framesPerRow - 2) / std::max(1, framesPerRow - 1)));
                    }
                }
                const int level = static_cast<int>(lround(loud[static_cast<size_t>(v)][(f0 + f1 - 1) / 2] * 64));
                // Its loudness, in the volume column, whatever effect the row has: where it begins, where it moves, and
                // down to silence, however little the last step.
                if (r == row || abs(level - volume) >= 6 || (level <= 1 && volume > level))
                {
                    cr.volume = level;
                    volume = level;
                }
                // The vibrato, where the row has no other effect: 64/x ticks (frames) a time round, and 2y periods
                // either way.
                if (vibratoBy > 0 && cr.effect == 0 && cr.param == 0)
                {
                    const int speed = std::max(1, std::min(15, static_cast<int>(lround(64.0 / vibratoFrames * framesPerRow / std::max(1, framesPerRow - 1)))));   // it moves on all a row's ticks but its first
                    const double periods = periodOf(pitch + up) * (pow(2.0, vibratoBy / 12) - 1);
                    const int depth = std::max(1, std::min(15, static_cast<int>(lround(periods / 2))));
                    cr.effect = 4;
                    cr.param = speed << 4 | depth;
                }
            }
        }
    }
    // Its speed: frames a row, at its rate (125, fifty ticks a second).
    Cell& first = at(0, 3);
    first.effect = 0xF;
    first.param = framesPerRow;
    if (fabs(rate - 50) > 0.5)
    {
        Cell& second = at(1, 3);
        second.effect = 0xF;
        second.param = std::max(32, std::min(255, static_cast<int>(lround(125 * rate / 50))));
    }

    // Its round: the rows before it, then a break if they don't fill their last pattern, the round from the top of the
    // next, and at its end a jump back to that.
    // An effect put on a row, on the channel with none there (the last if none is free).
    const auto putEffect = [&](std::vector<Cell>& into, long row, int effect, int param) {
        Cell* free = nullptr;
        for (int ch = channels - 1; ch >= 0 && !free; ch--)
        {
            Cell& c = into[static_cast<size_t>(row * channels + ch)];
            if (c.effect == 0 && c.param == 0) free = &c;
        }
        if (!free) free = &into[static_cast<size_t>(row * channels + channels - 1)];
        free->effect = effect;
        free->param = param;
    };
    // Without a round: ended where the tune is, not at its last pattern's end.
    if (!round.length && lastRow % 64) putEffect(cells, lastRow - 1, 0xD, 0);
    if (round.length)
    {
        std::vector<Cell> laid(static_cast<size_t>((roundAt * 64 + roundRows + 63) / 64 * 64 * channels));
        const auto put = [&](long row, int ch) -> Cell& { return laid[static_cast<size_t>(row * channels + ch)]; };
        for (long r = 0; r < roundRow + roundRows && r < patterns * 64; r++)
            for (int ch = 0; ch < channels; ch++) put(r < roundRow ? r : roundAt * 64 + r - roundRow, ch) = at(r, ch);
        if (roundRow % 64) putEffect(laid, roundRow - 1, 0xD, 0);   // the break, on the last row before the round
        putEffect(laid, roundAt * 64 + roundRows - 1, 0xB, static_cast<int>(roundAt));
        cells = laid;
        patterns = static_cast<long>(laid.size()) / (64 * channels);
    }

    // Written as an XM: each pattern 64 rows, its loudness in the volume column (its effect column left for slides
    // and vibratos), each instrument its one sample.
    xm::Song song;
    song.name = s.name;
    song.channels = channels;
    song.speed = framesPerRow;
    song.tempo = std::max(32, std::min(255, static_cast<int>(lround(125 * rate / 50))));
    for (long p = 0; p < patterns; p++)
    {
        song.orders.push_back(static_cast<int>(p));
        song.rows.push_back(64);
        std::vector<xm::Cell> laid(static_cast<size_t>(64 * channels));
        for (size_t i = 0; i < laid.size(); i++)
        {
            const size_t k = static_cast<size_t>(p * 64 * channels) + i;
            if (k >= cells.size()) break;
            const Cell& c = cells[k];
            xm::Cell& x = laid[i];
            x.note = xm::noteOfPeriod(c.period);
            x.instrument = c.sample;
            x.effect = c.effect;
            x.param = c.param;
            if (c.volume >= 0) x.volume = 0x10 + std::min(64, c.volume);
        }
        song.patterns.push_back(laid);
    }
    for (const Sample& smp : made_samples)
    {
        xm::Sample x;
        x.name = smp.name;
        for (signed char v : smp.data) x.data.push_back(static_cast<short>(v * 256));
        x.relative = smp.relative;
        x.finetune = std::max(-128, std::min(127, static_cast<int>(lround(tuning * 128))));   // the tune's own tuning, its notes on the semitones
        if (smp.loopLength > 2)
        {
            x.loopStart = smp.loopStart;
            x.loopLength = smp.loopLength;
        }
        song.instruments.push_back(x);
    }
    const std::string out = xm::write(song);
    std::ofstream o(std::filesystem::path(std::u8string(to.begin(), to.end())), std::ios::binary);
    if (!o.write(out.data(), static_cast<std::streamsize>(out.size())))
    {
        fprintf(stderr, "cannot write %s\n", to.c_str());
        return 1;
    }
    printf("%s: tune %d of %d, %ld notes, %zu instruments, %d frames a row at %.0f a second, %ld patterns%s", to.c_str(), tune, s.songs, notes, made_samples.size(),
           framesPerRow, rate, patterns, cut ? ", cut at 256 patterns" : "");
    const auto clock = [](double t) {
        char at[32];
        snprintf(at, sizeof(at), "%d:%04.1f", static_cast<int>(t) / 60, fmod(t, 60));
        return std::string(at);
    };
    if (round.length) printf(", %s long, then round again from %s", clock(tuneLength.seconds).c_str(), clock(tuneLength.from).c_str());
    else if (tuneLength.seconds > 0 && tuneLength.seconds <= seconds && !cut) printf(", %s long, to its end", clock(tuneLength.seconds).c_str());
    else printf(", its first %s", clock(std::min(static_cast<double>(frames.size()), static_cast<double>(patterns * 64 * framesPerRow + offset)) / rate).c_str());
    if (found > 128) printf(", %zu of its %zu instruments, the rest played by those nearest (%ld of %zu notes exactly)", made_samples.size(), found, exact, playedCount);
    if (merged) printf(", %zu instruments alike enough merged", merged);
    if (fabs(tuning) >= 0.05) printf(", its own tuning %+.0f cents: its notes on the semitones, its samples tuned to it", tuning * 100);
    printf("\n");
    return 0;
}
