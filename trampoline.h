#pragma once
#include <windows.h>
#include <string.h>
#include <stdint.h>

/*
 * Detour trampoline: runs the stolen prologue bytes, widens xmm1/xmm2
 * (min/max float args) symmetrically by `factor` times the range, then
 * jumps back to returnAddr. Flags and all GP regs except RAX (scratch at
 * function entry) are preserved.
 *
 * Only absolute (imm64) references are used, so the buffer can live
 * anywhere in the 64-bit address space.
 *
 * Returns bytes written, 0 on failure. *factorImm receives the offset of
 * the embedded factor immediate so it can be changed at runtime.
 */
static size_t build_trampoline(unsigned char* out,
                               const unsigned char* stolen, size_t stolenLen,
                               void* returnAddr,
                               volatile LONG* counter,
                               float factor,
                               size_t* factorImm)
{
    uint32_t fb;
    memcpy(&fb, &factor, 4);

    size_t p = 0;
    memcpy(out + p, stolen, stolenLen);
    p += stolenLen;

    out[p++] = 0x9C;                                   /* pushfq */

    out[p++] = 0x48; out[p++] = 0xB8;                  /* mov rax, counter */
    *(uint64_t*)(out + p) = (uint64_t)(uintptr_t)counter; p += 8;
    out[p++] = 0xF0; out[p++] = 0xFF; out[p++] = 0x00; /* lock inc dword [rax] */

    out[p++] = 0xB8;                                   /* mov eax, factorBits */
    *(uint32_t*)(out + p) = fb; p += 4;
    out[p++] = 0x66; out[p++] = 0x0F; out[p++] = 0x6E; out[p++] = 0xE8;  /* movd xmm5, eax */

    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x10; out[p++] = 0xC2;  /* movss xmm0, xmm2 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x5C; out[p++] = 0xC1;  /* subss xmm0, xmm1 */

    out[p++] = 0x31; out[p++] = 0xC0;                                    /* xor eax, eax */
    out[p++] = 0x66; out[p++] = 0x0F; out[p++] = 0x6E; out[p++] = 0xD8;  /* movd xmm3, eax */
    out[p++] = 0x0F; out[p++] = 0x2F; out[p++] = 0xC3;                   /* comiss xmm0, xmm3 */
    size_t jbeAt = p;
    out[p++] = 0x76; out[p++] = 0x00;                                    /* jbe skip */

    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x10; out[p++] = 0xD9;  /* movss xmm3, xmm1 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x59; out[p++] = 0xC5;  /* mulss xmm0, xmm5 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x5C; out[p++] = 0xD8;  /* subss xmm3, xmm0 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x10; out[p++] = 0xE2;  /* movss xmm4, xmm2 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x58; out[p++] = 0xE0;  /* addss xmm4, xmm0 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x10; out[p++] = 0xCB;  /* movss xmm1, xmm3 */
    out[p++] = 0xF3; out[p++] = 0x0F; out[p++] = 0x10; out[p++] = 0xD4;  /* movss xmm2, xmm4 */

    size_t skipTarget = p;
    out[jbeAt + 1] = (unsigned char)(skipTarget - (jbeAt + 2));

    out[p++] = 0x9D;                                   /* popfq */
    out[p++] = 0x48; out[p++] = 0xB8;                  /* mov rax, returnAddr */
    *(uint64_t*)(out + p) = (uint64_t)(uintptr_t)returnAddr; p += 8;
    out[p++] = 0xFF; out[p++] = 0xE0;                  /* jmp rax */

    if (factorImm)
        *factorImm = stolenLen + 1 + 10 + 3 + 1;       /* offset of the imm32 */

    return p;
}
