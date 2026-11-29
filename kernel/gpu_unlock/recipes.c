// SPDX-License-Identifier: GPL-2.0-only
#include "recipes.h"
#include "registers.h"

/* GA102 re-entrant call table. The Booter dispatches the frame RET into
 * these gadgets and performs the privileged writes from the value/address
 * slots. Offsets are relative to the signature image, not to BAR0.
 *
 * The write entry point and the six-write frame layout are Petri Krohn's:
 * enter reg_write_indirect() at 0x1110 with the address in r0 and the value in
 * r1, so the 0x1fce parameter shuffle is unnecessary. Skipping the prologue
 * also means r3 must already point at a word equal to r9 for the 0x1149 canary
 * check (0x6140 works: it holds the same canary); otherwise 0x811b stores 0x47
 * to I[0x1000] and spins. The skipped prologue also moves the epilogue frame:
 * 0x1156 pops r3..r0 from [sp..sp+0xc], skips the canary slot at sp+0x10 and
 * returns via sp+0x14, so one write consumes 0x18 bytes and the popped r0/r1
 * carry the next write's parameters.
 *
 * Stack: writes start at 0xff54, one 0x18 frame each. Cleanup starts at
 * 0xff54 + 6*0x18 = 0xffe4: 0x576b (SE/CSB handshake, data pointer derived
 * from sp) leaves r0=3, 0x84c8 turns that into r10=3 while r11's low byte is
 * already 0, then 0xd52 and the 0x81ee exit. The final return word is at
 * 0xfff4; a seventh write would need 0x1000c. The driver batches the family's
 * write table into launches of six and repeats the last entry to fill. */
static const struct gu_payload_word ga102_words[] = {
	{ 0x1100, 0x00000007 },
	{ 0xf93c, 0x00006140 },	/* 0x686 pop: r3 canary pointer, write 1 */
	{ 0xf950, 0x00001110 },	/* write 1: r0=address, r1=value */
	{ 0xf954, 0x00006140 },	/* frame 1: r3 for write 2 */
	{ 0xf968, 0x00001110 },	/* frame 1: ret -> write 2 */
	{ 0xf96c, 0x00006140 },	/* frame 2: r3 for write 3 */
	{ 0xf980, 0x00001110 },	/* frame 2: ret -> write 3 */
	{ 0xf984, 0x00006140 },	/* frame 3: r3 for write 4 */
	{ 0xf998, 0x00001110 },	/* frame 3: ret -> write 4 */
	{ 0xf99c, 0x00006140 },	/* frame 4: r3 for write 5 */
	{ 0xf9b0, 0x00001110 },	/* frame 4: ret -> write 5 */
	{ 0xf9b4, 0x00006140 },	/* frame 5: r3 for write 6 */
	{ 0xf9c8, 0x00001110 },	/* frame 5: ret -> write 6 */
	{ 0xf9cc, 0x00006140 },	/* frame 6: r3 (unused by cleanup) */
	{ 0xf9d8, 0x00000003 },	/* frame 6: r0 = 3 for 0xd52 */
	{ 0xf9e0, 0x0000576b },	/* frame 6: ret -> SE/CSB handshake */
	{ 0xf9e4, 0x000084c8 },	/* cleanup: r10 = r0 = 3, ret 0xd52 */
	{ 0xf9f0, 0x00000d52 },	/* cleanup: final pass */
	{ 0xf9f4, 0x000081ee },	/* HS clean exit */
};
static const struct gu_payload_slot ga102_slots[] = {
	{ 0xf944, 0xf948 },
	{ 0xf95c, 0xf960 },
	{ 0xf974, 0xf978 },
	{ 0xf98c, 0xf990 },
	{ 0xf9a4, 0xf9a8 },
	{ 0xf9bc, 0xf9c0 },
};
#define GU_PAYLOAD_V67(label) {					\
	.name = label,						\
	.size = 0xfa00,						\
	.fill = 0x0000019c,					\
	.slots = ga102_slots,				\
	.writes = sizeof(ga102_slots) / sizeof(ga102_slots[0]), \
	.words = ga102_words,				\
	.word_count = sizeof(ga102_words) / sizeof(ga102_words[0]), \
	.completion = GU_PAYLOAD_HALT_RESET_PLM,		\
}

static const struct gu_payload ga102_v67 = GU_PAYLOAD_V67("ga102-v67");

/* Only the masks needed by the GA10x compute recipe. */
static const struct gu_reg_write ga10x_plm[] = {
	{ GU_WPR_CFG_PLM_OFFSET, 	0xfffff0ff },
	{ GU_FEAT_PLM_OFFSET,    	0xffffffff },
};

/* Host side writes for speed unlocks */
static const struct gu_reg_write selectors[] = {
	{ GU_FEAT_SS0_OFFSET, GU_SS0_UNLOCK }, 
	{ GU_FEAT_SS1_OFFSET, GU_SS1_UNLOCK },
};

/* The GA10x SEC2 Booter. Its signature patch location is 0x8a10. */
static const struct gu_booter sec2_ga102 = {
	.file = GU_FW_BOOTER_GA102,
	.payload = &ga102_v67,
	.expect = {
		.image_size = 60416,
		.num_sigs = 2,
		.sig_bytes = 768,
		.os_data_off = 35328,
		.os_data_size = 25088,
		.app_code_size = 35072,
		.patch_loc = 35344,
		.ucode_id = 3,
	},
};

static const struct gu_fw_desc ga10x_fw = {
	.gsp = GU_FW_GSP_GA10X,
	.boot = GU_FW_BOOT_GA102,
	.desc = GU_FW_DESC_GA102,
	.signature_section = ".fwsignature_ga10x",
	.boot_size = 24576,
};

static const struct gu_family ga10x = {
	.name = "GA102/GA103/GA104/GA106/GA107",
	.privileged = GU_WRITE_TABLE(ga10x_plm),
	.host = GU_WRITE_TABLE(selectors),
	.fw = &ga10x_fw,
	.booter = &sec2_ga102,
	.feat_plm = GU_FEAT_PLM_OFFSET,
	.feat_ss0 = GU_FEAT_SS0_OFFSET,
	.feat_ss1 = GU_FEAT_SS1_OFFSET,
};

#define GA102(id) { id, 0x172, &ga10x }
#define GA103(id) { id, 0x173, &ga10x }
#define GA104(id) { id, 0x174, &ga10x }
#define GA106(id) { id, 0x176, &ga10x }
#define GA107(id) { id, 0x177, &ga10x }

static const struct gu_card cards[] = {
	/* GA102/GA103/GA104/GA106: RTX 30 series */
	GA102(0x2200), GA102(0x2203), GA102(0x2204), GA102(0x2205),
	GA102(0x2206), GA102(0x2207), GA102(0x2208), GA102(0x220a),
	GA102(0x220d), GA102(0x2216), GA102(0x222b), GA102(0x222f),

	GA103(0x2414),

	GA104(0x2480), GA104(0x2482), GA104(0x2483), GA104(0x2484),
	GA104(0x2486), GA104(0x2487), GA104(0x2488), GA104(0x2489),
	GA104(0x248a), GA104(0x248c), GA104(0x248d), GA104(0x248e),
	GA104(0x249c), GA104(0x249d), GA104(0x249f), GA104(0x24a0),
	GA104(0x24a4), GA104(0x24ac), GA104(0x24ad), GA104(0x24af),
	GA104(0x24bf), GA104(0x24c0), GA104(0x24c7), GA104(0x24c8),
	GA104(0x24c9), GA104(0x24dc), GA104(0x24dd), GA104(0x24df),
	GA104(0x24e0), 
		
	GA106(0x2501), GA106(0x2503), GA106(0x2504), GA106(0x2505),
	GA106(0x2507), GA106(0x2508), GA106(0x2509), GA106(0x252f),
	GA106(0x2544),

	/* GA106 mobile: RTX 3060 Laptop. */
	GA106(0x2520), GA106(0x2560),

	/* GA107: RTX 2050, RTX 3050 and their laptop parts. The chip id is
	 * hardware-confirmed for 0x25ed (RTX 2050, PR #357) and 0x25a5 (RTX 3050
	 * Mobile, PR #222); the rest come from the same family's ID list. */
	GA107(0x2582),
	GA107(0x25a0), GA107(0x25a2), GA107(0x25a4), GA107(0x25a5),
	GA107(0x25a6), GA107(0x25a7), GA107(0x25a9), GA107(0x25aa),
	GA107(0x25ab), GA107(0x25ac), GA107(0x25ad), GA107(0x25af),
	GA107(0x25b6), GA107(0x25b8), GA107(0x25b9), GA107(0x25ba),
	GA107(0x25bb), GA107(0x25bc), GA107(0x25bd), GA107(0x25be),
	GA107(0x25bf), GA107(0x25e0), GA107(0x25e2), GA107(0x25e5),
	GA107(0x25ec), GA107(0x25ed),
	GA107(0x25f9), GA107(0x25fa), GA107(0x25fb),
};

const struct gu_card *gu_card_find(u16 device)
{
	size_t i;
	for (i = 0; i < sizeof(cards) / sizeof(cards[0]); i++)
		if (cards[i].device == device)
			return &cards[i];
	return NULL;
}
