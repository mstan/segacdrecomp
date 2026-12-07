/* Synthetic 68000 program for native return checking: every way a callee can
 * leave other than an ordinary RTS to its call site. Base 0x1000, ends with
 * STOP. Expected: D0=8 (one per idiom), D1=7, D6=2, D2..D5=0, A7 restored.
 *   1 inline parameter     addq.l #2,(sp); rts
 *   2 replaced return      move.l #x,(sp); rts
 *   3 pushed return        pea x; rts            (stale slot left for main)
 *   4 skipped return       addq.l #4,sp; rts     (two levels deep)
 *   5 never returns        addq.l #4,sp; jmp x
 *   6 RTR                  move.w #ccr,-(sp); rtr
 *   7 RTE as a return      pea x; move sr,-(sp); rte
 *   8 ordinary nested calls (control)
 * The bytes skipped by idioms 1-3, 5 and 7 load D1..D5 with $63/$77, so a
 * native continuation at the static return address changes the result. */
#include <stdio.h>
#include <string.h>

static unsigned char image[0x200];
static void put(unsigned address, const unsigned short *words, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        image[address - 0x1000u + 2u * i] = (unsigned char)(words[i] >> 8);
        image[address - 0x1000u + 2u * i + 1u] = (unsigned char)words[i];
    }
}
#define PUT(address, ...) do { static const unsigned short w[] = {__VA_ARGS__}; \
    put((address), w, sizeof w / sizeof *w); } while (0)

int main(int argc, char **argv)
{
    if (argc != 3) return 1;
    PUT(0x1000, 0x7000, 0x7200,                 /* moveq #0,d0; moveq #0,d1 */
        0x4EB9, 0x0000, 0x1100,                 /* jsr S1 (ret $100A) */
        0x7263,                                 /* inline parameter word */
        0x5240,                                 /* $100C addq.w #1,d0 */
        0x4EB9, 0x0000, 0x1110,                 /* jsr S2 (ret $1014) */
        0x7477, 0x4E71,                         /* skipped */
        0x5240,                                 /* $1018 */
        0x4EB9, 0x0000, 0x1120,                 /* jsr S3 (ret $1020) */
        0x7677, 0x4E71,                         /* skipped */
        0x588F, 0x5240,                         /* $1024 addq.l #4,sp; addq.w #1,d0 */
        0x4EB9, 0x0000, 0x1130,                 /* $1028 jsr A4 (ret $102E) */
        0x5240,                                 /* $102E */
        0x4EB9, 0x0000, 0x1140,                 /* $1030 jsr S5 (ret $1036) */
        0x7877, 0x4E71,                         /* skipped */
        0x5240,                                 /* $103A */
        0x4EB9, 0x0000, 0x1150,                 /* $103C jsr S6 (ret $1042) */
        0x5240,                                 /* $1042 */
        0x4EB9, 0x0000, 0x1160,                 /* $1044 jsr S7 (ret $104A) */
        0x7A77, 0x4E71, 0x4E71,                 /* skipped */
        0x588F, 0x5240,                         /* $1050 addq.l #4,sp; addq.w #1,d0 */
        0x4EB9, 0x0000, 0x1170,                 /* $1054 jsr N8 */
        0x5240,                                 /* $105A */
        0x4E72, 0x2700);                        /* $105C stop #$2700 */
    PUT(0x1100, 0x5497, 0x7207, 0x4E75);        /* S1: addq.l #2,(sp); moveq #7,d1; rts */
    PUT(0x1110, 0x2EBC, 0x0000, 0x1018, 0x4E75);/* S2: move.l #$1018,(sp); rts */
    PUT(0x1120, 0x4879, 0x0000, 0x1024, 0x4E75);/* S3: pea $1024; rts */
    PUT(0x1130, 0x4EB9, 0x0000, 0x113A,         /* A4: jsr B4 (ret $1136) */
        0x7C77, 0x4E75,                         /* skipped; rts */
        0x588F, 0x4E75);                        /* B4 $113A: addq.l #4,sp; rts */
    PUT(0x1140, 0x588F, 0x4EF9, 0x0000, 0x103A);/* S5: addq.l #4,sp; jmp $103A */
    PUT(0x1150, 0x3F3C, 0x0015, 0x4E77);        /* S6: move.w #$15,-(sp); rtr */
    PUT(0x1160, 0x4879, 0x0000, 0x1050,         /* S7: pea $1050 */
        0x40E7, 0x4E73);                        /* move sr,-(sp); rte */
    PUT(0x1170, 0x4EB9, 0x0000, 0x1180,         /* N8: jsr N9 */
        0x5246, 0x4E75);                        /* addq.w #1,d6; rts */
    PUT(0x1180, 0x5246, 0x4E75);                /* N9: addq.w #1,d6; rts */
    FILE *f = fopen(argv[1], "wb");
    if (!f || fwrite(image, 1, sizeof image, f) != sizeof image || fclose(f)) return 1;
    static const char entries[] =
        "0x1000\n0x1100\n0x1110\n0x1120\n0x1130\n0x113A\n0x1140\n0x1150\n0x1160\n0x1170\n0x1180\n";
    f = fopen(argv[2], "wb");
    if (!f || fwrite(entries, 1, strlen(entries), f) != strlen(entries) || fclose(f)) return 1;
    return 0;
}
