/*
 * dasm6502.c -- the 6502 disassembler and opcode table (m6502.h).
 *
 * Undocumented opcodes use the names of the "NMOS 6510 Unintended Opcodes"
 * paper (SLO RLA SRE RRA SAX LAX DCP ISC ANC ALR ARR ANE LXA SBX SHA SHX SHY
 * TAS LAS JAM), which ca65 also accepts with --cpu 6502X.
 *
 * Copyright (C) 2026 Thomas Cherryhomes
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "m6502.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    char mn[4];
    uint8_t mode;
} op_t;

#define IMP M6502_AM_IMP
#define ACC M6502_AM_ACC
#define IMM M6502_AM_IMM
#define ZP  M6502_AM_ZP
#define ZPX M6502_AM_ZPX
#define ZPY M6502_AM_ZPY
#define ABS M6502_AM_ABS
#define ABX M6502_AM_ABX
#define ABY M6502_AM_ABY
#define IND M6502_AM_IND
#define IZX M6502_AM_IZX
#define IZY M6502_AM_IZY
#define REL M6502_AM_REL

static const op_t s_ops[256] = {
    /* $0x */
    {"BRK", IMP}, {"ORA", IZX}, {"JAM", IMP}, {"SLO", IZX}, {"NOP", ZP},  {"ORA", ZP},  {"ASL", ZP},  {"SLO", ZP},
    {"PHP", IMP}, {"ORA", IMM}, {"ASL", ACC}, {"ANC", IMM}, {"NOP", ABS}, {"ORA", ABS}, {"ASL", ABS}, {"SLO", ABS},
    /* $1x */
    {"BPL", REL}, {"ORA", IZY}, {"JAM", IMP}, {"SLO", IZY}, {"NOP", ZPX}, {"ORA", ZPX}, {"ASL", ZPX}, {"SLO", ZPX},
    {"CLC", IMP}, {"ORA", ABY}, {"NOP", IMP}, {"SLO", ABY}, {"NOP", ABX}, {"ORA", ABX}, {"ASL", ABX}, {"SLO", ABX},
    /* $2x */
    {"JSR", ABS}, {"AND", IZX}, {"JAM", IMP}, {"RLA", IZX}, {"BIT", ZP},  {"AND", ZP},  {"ROL", ZP},  {"RLA", ZP},
    {"PLP", IMP}, {"AND", IMM}, {"ROL", ACC}, {"ANC", IMM}, {"BIT", ABS}, {"AND", ABS}, {"ROL", ABS}, {"RLA", ABS},
    /* $3x */
    {"BMI", REL}, {"AND", IZY}, {"JAM", IMP}, {"RLA", IZY}, {"NOP", ZPX}, {"AND", ZPX}, {"ROL", ZPX}, {"RLA", ZPX},
    {"SEC", IMP}, {"AND", ABY}, {"NOP", IMP}, {"RLA", ABY}, {"NOP", ABX}, {"AND", ABX}, {"ROL", ABX}, {"RLA", ABX},
    /* $4x */
    {"RTI", IMP}, {"EOR", IZX}, {"JAM", IMP}, {"SRE", IZX}, {"NOP", ZP},  {"EOR", ZP},  {"LSR", ZP},  {"SRE", ZP},
    {"PHA", IMP}, {"EOR", IMM}, {"LSR", ACC}, {"ALR", IMM}, {"JMP", ABS}, {"EOR", ABS}, {"LSR", ABS}, {"SRE", ABS},
    /* $5x */
    {"BVC", REL}, {"EOR", IZY}, {"JAM", IMP}, {"SRE", IZY}, {"NOP", ZPX}, {"EOR", ZPX}, {"LSR", ZPX}, {"SRE", ZPX},
    {"CLI", IMP}, {"EOR", ABY}, {"NOP", IMP}, {"SRE", ABY}, {"NOP", ABX}, {"EOR", ABX}, {"LSR", ABX}, {"SRE", ABX},
    /* $6x */
    {"RTS", IMP}, {"ADC", IZX}, {"JAM", IMP}, {"RRA", IZX}, {"NOP", ZP},  {"ADC", ZP},  {"ROR", ZP},  {"RRA", ZP},
    {"PLA", IMP}, {"ADC", IMM}, {"ROR", ACC}, {"ARR", IMM}, {"JMP", IND}, {"ADC", ABS}, {"ROR", ABS}, {"RRA", ABS},
    /* $7x */
    {"BVS", REL}, {"ADC", IZY}, {"JAM", IMP}, {"RRA", IZY}, {"NOP", ZPX}, {"ADC", ZPX}, {"ROR", ZPX}, {"RRA", ZPX},
    {"SEI", IMP}, {"ADC", ABY}, {"NOP", IMP}, {"RRA", ABY}, {"NOP", ABX}, {"ADC", ABX}, {"ROR", ABX}, {"RRA", ABX},
    /* $8x */
    {"NOP", IMM}, {"STA", IZX}, {"NOP", IMM}, {"SAX", IZX}, {"STY", ZP},  {"STA", ZP},  {"STX", ZP},  {"SAX", ZP},
    {"DEY", IMP}, {"NOP", IMM}, {"TXA", IMP}, {"ANE", IMM}, {"STY", ABS}, {"STA", ABS}, {"STX", ABS}, {"SAX", ABS},
    /* $9x */
    {"BCC", REL}, {"STA", IZY}, {"JAM", IMP}, {"SHA", IZY}, {"STY", ZPX}, {"STA", ZPX}, {"STX", ZPY}, {"SAX", ZPY},
    {"TYA", IMP}, {"STA", ABY}, {"TXS", IMP}, {"TAS", ABY}, {"SHY", ABX}, {"STA", ABX}, {"SHX", ABY}, {"SHA", ABY},
    /* $Ax */
    {"LDY", IMM}, {"LDA", IZX}, {"LDX", IMM}, {"LAX", IZX}, {"LDY", ZP},  {"LDA", ZP},  {"LDX", ZP},  {"LAX", ZP},
    {"TAY", IMP}, {"LDA", IMM}, {"TAX", IMP}, {"LXA", IMM}, {"LDY", ABS}, {"LDA", ABS}, {"LDX", ABS}, {"LAX", ABS},
    /* $Bx */
    {"BCS", REL}, {"LDA", IZY}, {"JAM", IMP}, {"LAX", IZY}, {"LDY", ZPX}, {"LDA", ZPX}, {"LDX", ZPY}, {"LAX", ZPY},
    {"CLV", IMP}, {"LDA", ABY}, {"TSX", IMP}, {"LAS", ABY}, {"LDY", ABX}, {"LDA", ABX}, {"LDX", ABY}, {"LAX", ABY},
    /* $Cx */
    {"CPY", IMM}, {"CMP", IZX}, {"NOP", IMM}, {"DCP", IZX}, {"CPY", ZP},  {"CMP", ZP},  {"DEC", ZP},  {"DCP", ZP},
    {"INY", IMP}, {"CMP", IMM}, {"DEX", IMP}, {"SBX", IMM}, {"CPY", ABS}, {"CMP", ABS}, {"DEC", ABS}, {"DCP", ABS},
    /* $Dx */
    {"BNE", REL}, {"CMP", IZY}, {"JAM", IMP}, {"DCP", IZY}, {"NOP", ZPX}, {"CMP", ZPX}, {"DEC", ZPX}, {"DCP", ZPX},
    {"CLD", IMP}, {"CMP", ABY}, {"NOP", IMP}, {"DCP", ABY}, {"NOP", ABX}, {"CMP", ABX}, {"DEC", ABX}, {"DCP", ABX},
    /* $Ex */
    {"CPX", IMM}, {"SBC", IZX}, {"NOP", IMM}, {"ISC", IZX}, {"CPX", ZP},  {"SBC", ZP},  {"INC", ZP},  {"ISC", ZP},
    {"INX", IMP}, {"SBC", IMM}, {"NOP", IMP}, {"SBC", IMM}, {"CPX", ABS}, {"SBC", ABS}, {"INC", ABS}, {"ISC", ABS},
    /* $Fx */
    {"BEQ", REL}, {"SBC", IZY}, {"JAM", IMP}, {"ISC", IZY}, {"NOP", ZPX}, {"SBC", ZPX}, {"INC", ZPX}, {"ISC", ZPX},
    {"SED", IMP}, {"SBC", ABY}, {"NOP", IMP}, {"ISC", ABY}, {"NOP", ABX}, {"SBC", ABX}, {"INC", ABX}, {"ISC", ABX},
};

static const char *const s_doc_names[] = {
    "ADC", "AND", "ASL", "BCC", "BCS", "BEQ", "BIT", "BMI", "BNE", "BPL", "BRK", "BVC", "BVS", "CLC",
    "CLD", "CLI", "CLV", "CMP", "CPX", "CPY", "DEC", "DEX", "DEY", "EOR", "INC", "INX", "INY", "JMP",
    "JSR", "LDA", "LDX", "LDY", "LSR", "ORA", "PHA", "PHP", "PLA", "PLP", "ROL", "ROR",
    "RTI", "RTS", "SBC", "SEC", "SED", "SEI", "STA", "STX", "STY", "TAX", "TAY", "TSX", "TXA", "TXS",
    "TYA",
};

static bool is_undoc(int op)
{
    if (op == 0xEA)
        return false;
    if (op == 0xEB)
        return true;
    for (size_t i = 0; i < sizeof s_doc_names / sizeof s_doc_names[0]; i++)
        if (!strcmp(s_ops[op].mn, s_doc_names[i]))
            return false;
    return true;    /* NOPs other than $EA, JAM and the undocumented names */
}

static int mode_len(int mode)
{
    switch (mode)
    {
    case IMP: case ACC: return 1;
    case ABS: case ABX: case ABY: case IND: return 3;
    default: return 2;
    }
}

int m6502_oplen(uint8_t opcode)
{
    return mode_len(s_ops[opcode].mode);
}

static bool mn_is(int op, const char *const *names, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (!strcmp(s_ops[op].mn, names[i]))
            return true;
    return false;
}

static const char *const s_rmw[] = {"ASL", "LSR", "ROL", "ROR", "INC", "DEC",
                                    "SLO", "RLA", "SRE", "RRA", "DCP", "ISC"};
static const char *const s_wr[] = {"STA", "STX", "STY", "SAX", "SHA", "SHX", "SHY", "TAS"};

int m6502_opcycles(uint8_t op)
{
    const op_t *o = &s_ops[op];
    if (!strcmp(o->mn, "JAM"))
        return 11;
    switch (op)
    {
    case 0x00: return 7;                        /* BRK */
    case 0x20: case 0x40: case 0x60: return 6;  /* JSR RTI RTS */
    case 0x4C: return 3;
    case 0x6C: return 5;
    case 0x08: case 0x48: return 3;             /* PHP PHA */
    case 0x28: case 0x68: return 4;             /* PLP PLA */
    case 0x93: return 6;                        /* SHA (zp),Y */
    case 0x9B: case 0x9C: case 0x9E: case 0x9F: return 5;
    default: break;
    }
    bool rmw = mn_is(op, s_rmw, sizeof s_rmw / sizeof s_rmw[0]);
    bool w = mn_is(op, s_wr, sizeof s_wr / sizeof s_wr[0]);
    switch (o->mode)
    {
    case IMP: case ACC: case IMM: case REL: return 2;
    case ZP: return rmw ? 5 : 3;
    case ZPX: case ZPY: return rmw ? 6 : 4;
    case ABS: return rmw ? 6 : 4;
    case ABX: case ABY: return rmw ? 7 : w ? 5 : 4;
    case IZX: return rmw ? 8 : 6;
    case IZY: return rmw ? 8 : w ? 6 : 5;
    default: return 2;
    }
}

int m6502_dasm(uint16_t pc, const uint8_t b[3], m6502_dasm_t *out)
{
    const op_t *o = &s_ops[b[0]];
    int len = mode_len(o->mode);
    uint16_t w = (uint16_t)(b[1] | b[2] << 8);
    memset(out, 0, sizeof *out);
    memcpy(out->mnemonic, o->mn, 4);
    out->mode = o->mode;
    out->length = len;
    out->target = -1;
    if (is_undoc(b[0]))
        out->flags |= M6502_DASM_UNDOC;

    switch (o->mode)
    {
    case IMP: snprintf(out->text, sizeof out->text, "%s", o->mn); break;
    case ACC: snprintf(out->text, sizeof out->text, "%s A", o->mn); break;
    case IMM: snprintf(out->text, sizeof out->text, "%s #$%02X", o->mn, b[1]); break;
    case ZP:  snprintf(out->text, sizeof out->text, "%s $%02X", o->mn, b[1]); out->target = b[1]; break;
    case ZPX: snprintf(out->text, sizeof out->text, "%s $%02X,X", o->mn, b[1]); out->target = b[1]; break;
    case ZPY: snprintf(out->text, sizeof out->text, "%s $%02X,Y", o->mn, b[1]); out->target = b[1]; break;
    case ABS: snprintf(out->text, sizeof out->text, "%s $%04X", o->mn, w); out->target = w; break;
    case ABX: snprintf(out->text, sizeof out->text, "%s $%04X,X", o->mn, w); out->target = w; break;
    case ABY: snprintf(out->text, sizeof out->text, "%s $%04X,Y", o->mn, w); out->target = w; break;
    case IND: snprintf(out->text, sizeof out->text, "%s ($%04X)", o->mn, w); out->target = w; break;
    case IZX: snprintf(out->text, sizeof out->text, "%s ($%02X,X)", o->mn, b[1]); out->target = b[1]; break;
    case IZY: snprintf(out->text, sizeof out->text, "%s ($%02X),Y", o->mn, b[1]); out->target = b[1]; break;
    case REL:
    {
        uint16_t dest = (uint16_t)(pc + 2 + (int8_t)b[1]);
        snprintf(out->text, sizeof out->text, "%s $%04X", o->mn, dest);
        out->target = dest;
        out->flags |= M6502_DASM_BRANCH;
        break;
    }
    default: break;
    }

    switch (b[0])
    {
    case 0x20: out->flags |= M6502_DASM_CALL; break;
    case 0x40: case 0x60: out->flags |= M6502_DASM_RET; break;
    case 0x4C: out->flags |= M6502_DASM_JUMP; break;
    case 0x6C: out->flags |= M6502_DASM_JUMP; out->target = -1; break;
    case 0x00: out->flags |= M6502_DASM_BRK; break;
    default: break;
    }
    if (!strcmp(o->mn, "JAM"))
        out->flags |= M6502_DASM_JAM;
    return len;
}
