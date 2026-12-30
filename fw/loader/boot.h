/* The v90d loader: what the stock boot loader starts from our "core"
 * partition, in place of a kernel. It finds our system image in "base",
 * checks it, copies it to where it runs and starts it; and it is what gets
 * the box back to the stock firmware, without anybody's help, when our
 * system does not come up.
 *
 * Why it exists: the stock boot loader (`gsboot`, HARDWARE.md) only starts
 * what is in "core", 1280 KiB, and our kernel with its system inside is
 * larger. And `gsboot` has no way back from an image that passes its
 * checksum and then hangs.
 *
 * This file is the deciding part, plain C99 with no library, tested on the
 * host (test/test_boot.c) against the same flash model as the flash driver.
 * start.S and hw.c are the parts that only exist on the box.
 *
 * Flash layout it relies on (physical offsets, both sets of the stock
 * layout; the stock upgrade installs into whichever set is not running):
 *
 *   set A: core 0x060000, base 0x2E0000      set B: core 0x1A0000, base 0x5E0000
 *
 *   core + 0x00000   stock partition header, then the loader as a U-Boot image
 *   core + 0x10000   the state word: one bit cleared per start attempt,
 *                    all ones again (sector erased) once our system is up
 *   base + 0x00000   stock partition header
 *   base + 0x00200   our system: U-Boot image header, zImage with device tree
 *
 * Giving up means: the first word of our own "core" (the signature the
 * stock boot loader looks for) is programmed to zero, then a reset. With our
 * set no longer valid `gsboot` starts the stock set, which we never write.
 * Programming, not erasing: a program that is cut short leaves the
 * signature either good or bad, while a sector erase cut short could leave
 * a good signature in front of a length field of rubbish, and `gsboot`
 * adds up the checksum over whatever length it finds there.
 *
 * Written for the v90d project; no vendor code. */
#ifndef V90D_LOADER_BOOT_H
#define V90D_LOADER_BOOT_H
#include <stdint.h>
#include "qspi.h"

#define LD_CORE_A     0x060000ul
#define LD_CORE_B     0x1A0000ul
#define LD_BASE_A     0x2E0000ul
#define LD_BASE_B     0x5E0000ul
#define LD_BASE_SIZE  0x300000ul
#define LD_GS_HDR     0x200u            /* the stock partition header */
#define LD_STATE_OFF  0x10000ul         /* in our core: the state word's sector */
#define LD_MAX_TRIES  3                 /* starts without a confirmation before we give up */
#define LD_LOAD       0xC8008000ul      /* where the system image runs (its U-Boot header must say so) */
/* One system image serves both processors the stock firmware knows: base
 * carries no processor in its name, so a DVF9918 and a DVF9919 box install
 * the same file. Only core differs (ht802core.bin and
 * ht802core.dvf9919.bin), so a loader is built for each
 * (`make -C fw/loader SOC=dvf9919`; refs/dvf9919-facts.md):
 *   LD_RUN       where this loader puts the system image and enters it. On
 *                the DVF9918 that is LD_LOAD. The DVF9919's RAM starts at
 *                0x40000000, so its loader puts the same image (header
 *                still naming LD_LOAD: the zImage does not care where it
 *                runs) at 0x40008000, where the stock kernel of those boards
 *                runs too.
 *   LD_DTB_SWAP  the image ends in the DVF9918 board's device tree, which
 *                the kernel takes before anything handed to it. The
 *                DVF9919's loader carries its board's tree and puts it in
 *                that one's place in RAM (ld_env.dtb).
 *   LD_COUNT_FIRST  when the start is counted. `gsboot` starts our core
 *                again after every reset, so whatever hangs or resets the
 *                box before the count is written does so on every start,
 *                for ever: only a clip on the flash gets such a box back.
 *                The DVF9918's loader reads and checks the whole image
 *                (3 MiB through the flash window into RAM) before it
 *                counts; that order has run on units of every DVF9918
 *                board and is kept, so its octets stay those of the
 *                releases. No DVF9919 unit has run anything of ours, so
 *                its loader counts first, right after the reads that tell
 *                it which set and which board it is on: from then on a hang
 *                or a reset anywhere (the image's copy and check, the tree
 *                swap, the kernel) is a counted start, and the fourth start
 *                hands the box back to stock. What runs before the count is
 *                start.S, the flash controller's setup and a few reads of
 *                the flash, and the count's own page program
 *                (refs/dvf9919-facts.md, "The loader's early path"). */
#ifdef LD_SOC_DVF9919
#define LD_RUN        0x40008000ul
#define LD_DTB_SWAP   1
#define LD_COUNT_FIRST 1
#else
#define LD_RUN        LD_LOAD
#define LD_DTB_SWAP   0
#define LD_COUNT_FIRST 0
#endif
#define LD_BOARD_OFF  0x4020ul          /* the board's part number, text, in "factory" */
#define LD_LOADER_NAME "v90d-loader"    /* image name of the loader in core */
#define LD_SYSTEM_NAME "v90d"           /* image name of the system in base */
/* boards this has run on: the part number as the factory wrote it into
 * "factory" (also what the running system's flash tool goes by), each with
 * its model, so the flash tool can check a file is for this box's model.
 * The loader uses only the part number; the model names are in NV_MODELS.
 * Before a part number is added, check which SLIC the board has: a Si3228x
 * gives the same ID as a Si3226x, and the line driver would start it as one. */
struct ld_board { const char *part, *model; };
/* the HT812 boards: only in the HT812's own file (make release-ht812) */
#ifdef V90D_HT812
#define LD_BOARDS_HT812 , { "9610005015B", "ht812" }, { "9610005015A", "ht812" }
#else
#define LD_BOARDS_HT812
#endif
#define LD_BOARDS     { { "9610003725A", "ht802" },  /* HT802 V2.5A: the unit this was made on */ \
                        { "9611003610A", "ht801" },  /* HT801 V1.0A: from a flash dump, not tried on a unit */ \
                        { "9610003611C", "ht801" },  /* HT801 V1.1C: the same */ \
                        { "9610003716A", "ht802" },  /* HT802 V1.6A: issue #4, confirmed by its owner; still under the untried rule */ \
                        { "9610003716C", "ht802" },  /* HT802 V1.6C: owner's bench build, PHONE 2 dial-up tested; untried rule */ \
                        { "9610003610A", "ht801" },  /* HT801 V1.0A: from a unit's status page */ \
                        { "9610003611A", "ht801" },  /* HT801 V1.1A: the bench unit, part 9610003611A */ \
                        { "9610003721A", "ht802" },  /* HT802 V2.1A: issue #26, confirmed by its owner on v0.11.1-rc1; still under the untried rule */ \
                        { "9610003715A", "ht802" },  /* HT802 V1.5A: issue #48, confirmed by its owner on v0.14.5-rc1 (a V.90 call); still under the untried rule */ \
                        { "9610003730A", "ht802" },  /* HT802 V3.0A: issue #115, untried */ \
                        { "9610003715B", "ht802" },  /* HT802 V1.5B: issue #131, confirmed by its owner */ \
                        { "9610006311A", "ht813" },  /* HT813: the bench unit, label 961-00063-11A004, factory text read on it; runs v90d from flash, still under the untried rule */ \
                        { "9610006311E", "ht813" },  /* HT813 V1.1E: issue #139, starts v90d on its owner's unit, no call tried; under the untried rule */ \
                        { "9610003630A", "ht801" } /* HT801 V3.0A: issue #75, confirmed by its owner on v0.17.3-rc1 (calls through its port); still under the untried rule */ \
                        LD_BOARDS_HT812 }
/* how many at the head of LD_BOARDS a unit has run: on the others a start
 * is confirmed only once the network has been heard (fw/rcS) */
#define LD_BOARDS_TRIED 1

typedef struct {
    qspi_io        io;          /* the flash controller and its memory window */
    const uint8_t *fdt;         /* the device tree the boot loader handed over, or 0 */
    uint32_t       fdt_max;     /* how many octets of it may be read */
    uint8_t       *ram;         /* where address LD_RUN is */
    uint32_t       ram_max;     /* how much may be written there */
#if LD_DTB_SWAP
    const uint8_t *dtb;         /* the board's device tree, put in place of the image's own; 0: leave the image as it is (host tests) */
    uint32_t       dtb_len;
#endif
} ld_env;

enum { LD_RESET = 0, LD_BOOT = 1 };
enum {
    LD_W_OK = 0,
    LD_W_FLASH,                 /* controller dead, or a flash chip we do not know */
    LD_W_BOARD,                 /* a board we never tried */
    LD_W_TRIES,                 /* started LD_MAX_TRIES times and never confirmed */
    LD_W_NOIMAGE,               /* no system image of ours that checks */
    LD_W_RECORD                 /* the attempt could not be written down */
};
typedef struct {
    int      action;            /* LD_BOOT: the image is at LD_RUN, start it. LD_RESET: reset the box */
    int      why;
    int      set;               /* the set we were started from: 0 = A, 1 = B, -1 = not known */
    int      image_set;         /* the set whose base the image came from */
    uint32_t size;              /* octets at LD_LOAD */
    int      tries;             /* attempts counted, this one included */
} ld_result;

void ld_run(const ld_env *e, ld_result *r);

/* the pieces, for the tests and for the running system's flash tool
 * (fw/tools/nvboot.c), which must judge the flash as the loader does */
uint32_t ld_crc32(uint32_t crc, const uint8_t *p, uint32_t n);     /* as zlib's: start with 0, feed on */
int      ld_set_from_fdt(const uint8_t *fdt, uint32_t max);        /* "bootpartition=N" in it: 0, 1, or -1 */
int      ld_tries(uint32_t state_word);                            /* attempts counted in a state word */
/* g: the first 0x34 octets of a core partition, h: the 64 at LD_GS_HDR in
 * it. Does that core hold our loader? */
int      ld_loader_hdr(const uint8_t *g, const uint8_t *h);
/* h: 64 octets that should be the U-Boot header of a system image of ours.
 * The length of the data behind it if the loader would take the image (the
 * data's CRC-32 still to be checked against h + 24), else 0. */
uint32_t ld_image_hdr(const uint8_t *h);
#if LD_DTB_SWAP
/* the image of n octets at e->ram with e->dtb in place of its own tree:
 * the new length, or 0 if the image is not a zImage with one tree appended
 * or the result does not fit (e->dtb 0: n, nothing done) */
uint32_t ld_dtb_swap(const ld_env *e, uint32_t n);
#endif

#if defined(V90D_HT812) && LD_DTB_SWAP
/* The HT812 has one tree for each mode of its Ethernet MAC. The boot loader
 * takes the mode from the factory data and writes it to bits 7:5 of the
 * register at LD_ETH_MODE_REG before it starts anything: 1 is RGMII, 4 is
 * RMII. */
#define LD_ETH_MODE_REG 0x05200004ul
/* Put the tree for the mode in `reg` into e->dtb. For any other mode the tree
 * is left without a length: ld_run then starts nothing and hands the box back
 * to the original firmware. */
void ld_pick_tree(ld_env *e, uint32_t reg, const uint8_t *rmii, uint32_t rmii_len, const uint8_t *rgmii, uint32_t rgmii_len);
#endif

static inline uint32_t ld_core_of(int set) { return set ? LD_CORE_B : LD_CORE_A; }
static inline uint32_t ld_base_of(int set) { return set ? LD_BASE_B : LD_BASE_A; }
static inline uint32_t ld_be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline uint32_t ld_le32(const uint8_t *p) { return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0]; }

#endif
