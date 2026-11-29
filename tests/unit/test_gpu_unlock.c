/* SPDX-License-Identifier: GPL-2.0-only
 * Host-side tests for everything in the module that is not hardware I/O:
 * the recipe table, the layout arithmetic, the WPR-meta packer, the boot
 * descriptor, radix, ELF and VBIOS parsers. The transaction itself (MMIO,
 * PCI, DMA, FWSEC/Booter launch) needs the card and is not covered here.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "gfw_eval.h"
#include "layout_610.h"
#include "payload.h"
#include "prep_610.h"
#include "recipes.h"
#include "status.h"
#include "vbios_610.h"

static unsigned int checks, failures;

#define CHECK(cond) do {						\
	checks++;							\
	if (!(cond)) {							\
		failures++;						\
		fprintf(stderr, "FAIL %s:%u: %s\n", __FILE__, __LINE__, #cond); \
	}								\
} while (0)

#define CHECK_EQ(got, want) do {					\
	long long _g = (long long)(got), _w = (long long)(want);	\
	checks++;							\
	if (_g != _w) {							\
		failures++;						\
		fprintf(stderr, "FAIL %s:%u: %s == %#llx, want %#llx\n",	\
			__FILE__, __LINE__, #got, _g, _w);		\
	}								\
} while (0)

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static void put16(u8 *p, u16 v) { p[0] = v; p[1] = v >> 8; }
static void put32(u8 *p, u32 v) { put16(p, v); put16(p + 2, v >> 16); }
static void put64(u8 *p, u64 v) { put32(p, v); put32(p + 4, v >> 32); }

static u32 get32(const u8 *p)
{
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static u64 get64(const u8 *p)
{
	return (u64)get32(p) | ((u64)get32(p + 4) << 32);
}

/* The table carries Ampere GA10x only: no Turing, no Ada, no GA100. */
static void test_cards_are_ampere_only(void)
{
	static const u16 ampere[] = {
		0x2208,	/* GA102 RTX 3080 Ti */
		0x2204,	/* GA102 RTX 3090 */
		0x2488,	/* GA104 RTX 3070 Ti */
		0x2504,	/* GA106 RTX 3060 */
		0x2414,	/* GA103 */
	};
	static const u16 removed[] = {
		0x1e04, 0x1e81, 0x1f06,	/* TU102 / TU104 / TU106 */
		0x2684, 0x2704, 0x2782, 0x2803, 0x2882,	/* AD102..AD107 */
		0x20b0, 0x20f1,	/* GA100: never in the table */
	};
	static const u32 chips[] = { 0x172, 0x173, 0x174, 0x176, 0x177 };
	unsigned int i, j;

	for (i = 0; i < ARRAY_SIZE(ampere); i++) {
		const struct gu_card *card = gu_card_find(ampere[i]);

		CHECK(card != NULL);
		if (!card)
			continue;
		CHECK(strcmp(card->family->name, "GA102/GA103/GA104/GA106/GA107") == 0);
		for (j = 0; j < ARRAY_SIZE(chips); j++)
			if (card->chip == chips[j])
				break;
		CHECK(j < ARRAY_SIZE(chips));
	}
	for (i = 0; i < ARRAY_SIZE(removed); i++)
		CHECK(gu_card_find(removed[i]) == NULL);
	CHECK(gu_card_find(0xffff) == NULL);
}

/* Ampere device IDs taken from the upstream PRs: GA107 (0x177) from #231,
 * #245, #357, #327 and #222, and the GA106 mobile IDs from #313/#329/#340.
 * 0x25ed and 0x25a5 are the two with a hardware-confirmed chip ID.
 */
static void test_ampere_device_ids(void)
{
	static const struct { u16 id; u32 chip; const char *note; } ids[] = {
		{ 0x2582, 0x177, "RTX 3050 8GB" },
		{ 0x25a0, 0x177, "GA107" }, { 0x25a2, 0x177, "GA107" },
		{ 0x25a5, 0x177, "RTX 3050 Mobile" }, { 0x25a6, 0x177, "GA107" },
		{ 0x25a7, 0x177, "GA107" }, { 0x25a9, 0x177, "GA107" },
		{ 0x25aa, 0x177, "GA107" }, { 0x25ab, 0x177, "GA107" },
		{ 0x25ac, 0x177, "GA107" }, { 0x25ad, 0x177, "GA107" },
		{ 0x25af, 0x177, "GA107" }, { 0x25b6, 0x177, "GA107" },
		{ 0x25b8, 0x177, "GA107" }, { 0x25b9, 0x177, "GA107" },
		{ 0x25ba, 0x177, "GA107" }, { 0x25bb, 0x177, "GA107" },
		{ 0x25bc, 0x177, "GA107" }, { 0x25bd, 0x177, "GA107" },
		{ 0x25be, 0x177, "GA107" }, { 0x25bf, 0x177, "GA107" },
		{ 0x25e0, 0x177, "GA107" }, { 0x25e2, 0x177, "GA107" },
		{ 0x25e5, 0x177, "GA107" }, { 0x25ec, 0x177, "RTX 3050 6GB Laptop" },
		{ 0x25ed, 0x177, "RTX 2050" }, { 0x25f9, 0x177, "GA107" },
		{ 0x25fa, 0x177, "GA107" }, { 0x25fb, 0x177, "GA107" },
		{ 0x2520, 0x176, "RTX 3060 Laptop" }, { 0x2560, 0x176, "RTX 3060 Laptop" },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(ids); i++) {
		const struct gu_card *card = gu_card_find(ids[i].id);

		checks++;
		if (!card || card->chip != ids[i].chip) {
			failures++;
			fprintf(stderr, "FAIL %04x (%s): %s, chip %#x want %#x\n",
				ids[i].id, ids[i].note, card ? "wrong chip" : "missing",
				card ? card->chip : 0, ids[i].chip);
		}
	}
}

/* The GA102 recipe is the audit result: two privileged PLM writes, then the two
 * speed selectors the host writes directly. */
static void test_ga102_recipe(void)
{
	const struct gu_card *card = gu_card_find(0x2208);
	const struct gu_family *f;
	const struct gu_payload *p;

	CHECK(card != NULL);
	if (!card)
		return;
	f = card->family;
	CHECK_EQ(card->chip, 0x172);
	CHECK_EQ(f->feat_plm, GU_FEAT_PLM_OFFSET);
	CHECK_EQ(f->feat_ss0, GU_FEAT_SS0_OFFSET);
	CHECK_EQ(f->feat_ss1, GU_FEAT_SS1_OFFSET);

	CHECK_EQ(f->privileged.count, 2);
	CHECK_EQ(f->privileged.entries[0].addr, GU_WPR_CFG_PLM_OFFSET);
	CHECK_EQ(f->privileged.entries[0].value, 0xfffff0ff);
	CHECK_EQ(f->privileged.entries[1].addr, GU_FEAT_PLM_OFFSET);
	CHECK_EQ(f->privileged.entries[1].value, 0xffffffff);

	CHECK_EQ(f->host.count, 2);
	CHECK_EQ(f->host.entries[0].addr, GU_FEAT_SS0_OFFSET);
	CHECK_EQ(f->host.entries[0].value, GU_SS0_UNLOCK);
	CHECK_EQ(f->host.entries[1].addr, GU_FEAT_SS1_OFFSET);
	CHECK_EQ(f->host.entries[1].value, GU_SS1_UNLOCK);

	CHECK(f->fw != NULL);
	CHECK(f->booter != NULL);
	if (!f->fw || !f->booter)
		return;
	CHECK(strcmp(f->fw->gsp, "gpu-unlock/610.43.03/gsp_ga10x.bin") == 0);
	CHECK(strcmp(f->fw->boot, "gpu-unlock/610.43.03/gsp_boot_ga102.bin") == 0);
	CHECK(strcmp(f->fw->desc, "gpu-unlock/610.43.03/gsp_boot_desc_ga102.bin") == 0);
	CHECK(strcmp(f->booter->file, "gpu-unlock/610.43.03/booter_load_ga102.bin") == 0);
	CHECK_EQ(f->fw->boot_size, 24576);
	CHECK_EQ(f->booter->expect.image_size, 60416);
	CHECK_EQ(f->booter->expect.num_sigs, 2);
	CHECK_EQ(f->booter->expect.sig_bytes, 768);

	p = f->booter->payload;
	CHECK(p != NULL);
	if (!p)
		return;
	CHECK_EQ(gu_payload_check(p), 0);
	CHECK_EQ(p->size, 0xfa00);
	CHECK_EQ(p->writes, 6);
	CHECK_EQ(p->completion, GU_PAYLOAD_HALT_RESET_PLM);
}

/* Layout arithmetic for a 12 GiB GA102 with the WPR2 carve at the top. */
static void test_layout_ga102(void)
{
	const u64 fb = 12288ull << 20, image = 84ull << 20;
	struct gpu_unlock_layout_in in = {
		.usable_fb = fb,
		.vga_base = fb - (1ull << 20),
		.mmu_lock_valid = false,
		.frts_size = 1ull << 20,
		.boot_size = 24576,
		.image_size = image,
		.nonwpr_size = 1ull << 20,
		.heap_request = 88ull << 20,
	};
	struct gpu_unlock_layout_out out, want;
	struct gpu_unlock_wpr_args args = {
		.image_size = image,
		.frts_size = 1ull << 20,
		.radix_dma = 0x10000000,
		.boot_dma = 0x20000000,
		.signature_dma = 0x30000000,
		.signature_size = 0xfa00,
		.boot = { .image_size = 24576 },
	};
	u8 meta[GU_WPR_META_SIZE];

	CHECK_EQ(gpu_unlock_layout(&in, &out), 0);
	CHECK_EQ(out.reserved_top, in.vga_base);
	CHECK_EQ(out.wpr_end, in.vga_base);
	CHECK_EQ(out.frts_offset, out.wpr_end - in.frts_size);
	CHECK(out.boot_offset < out.frts_offset);
	CHECK_EQ(out.boot_offset % 4096, 0);
	CHECK_EQ(out.frts_offset - out.boot_offset, in.boot_size);
	CHECK(out.gsp_offset + image <= out.boot_offset);
	CHECK_EQ(out.gsp_offset % 65536, 0);
	CHECK(out.heap_offset % (1ull << 20) == 0);
	CHECK(out.heap_size == ((out.gsp_offset - out.heap_offset) & ~((1ull << 20) - 1)));
	CHECK(out.wpr_start < out.heap_offset);
	CHECK_EQ(out.heap_offset - out.wpr_start, 1ull << 20);
	CHECK_EQ(out.wpr_start - out.nonwpr_start, 1ull << 20);
	/* GA102 has no scrubber: every reservation stays in the pre-scrubbed top. */
	CHECK(out.nonwpr_start >= in.usable_fb - (256ull << 20));

	/* The packed metadata is what the Booter consumes, so check the fields. */
	args.fb_size = in.usable_fb;
	args.vga_offset = in.vga_base;
	CHECK_EQ(gpu_unlock_wpr_meta_pack(meta, &out, &args), 0);
	CHECK_EQ(get64(meta), GU_WPR_META_MAGIC);
	CHECK_EQ(get64(meta + 16), args.radix_dma);
	CHECK_EQ(get64(meta + 24), image);
	CHECK_EQ(get64(meta + 40), in.boot_size);
	CHECK_EQ(get64(meta + 80), args.signature_size);
	CHECK_EQ(get64(meta + 152), out.frts_offset);
	CHECK_EQ(get64(meta + 160), in.frts_size);
	CHECK_EQ(get64(meta + 168), out.wpr_end);
	CHECK_EQ(get64(meta + 192), in.usable_fb - in.vga_base);

	/* A request that cannot fit is rejected, never clamped. */
	want = out;
	in.vga_base = 64ull << 20;
	CHECK(gpu_unlock_layout(&in, &want) < 0);
	in.vga_base = 0;
	CHECK_EQ(gpu_unlock_layout(&in, &want), -EINVAL);
	in.usable_fb = 0;
	in.vga_base = fb - (1ull << 20);
	CHECK_EQ(gpu_unlock_layout(&in, &want), -EINVAL);
	CHECK_EQ(gpu_unlock_layout(NULL, &want), -EINVAL);
}

/* The meta packer refuses inconsistent reservations and unaligned DMA. */
static void test_wpr_meta_pack(void)
{
	struct gpu_unlock_layout_out out = {
		.nonwpr_start = 0x10000000,
		.wpr_start = 0x10100000,
		.heap_offset = 0x15000000,
		.heap_size = 0x5000000,
		.gsp_offset = 0x1a000000,
		.boot_offset = 0x1a100000,
		.frts_offset = 0x1a200000,
		.wpr_end = 0x1a300000,
	};
	struct gpu_unlock_wpr_args args = {
		.fb_size = 0x20000000,
		.vga_offset = 0x1ff00000,
		.frts_size = 0x100000,
		.image_size = 0x100000,
		.radix_dma = 0x10000000,
		.boot_dma = 0x20000000,
		.signature_dma = 0x30000000,
		.signature_size = 0xfa00,
		.boot = { .image_size = 0x6000, .code_offset = 0x100,
			  .data_offset = 0x1000, .manifest_offset = 0x2000 },
	};
	u8 meta[GU_WPR_META_SIZE];

	CHECK_EQ(gpu_unlock_wpr_meta_pack(meta, &out, &args), 0);
	CHECK(gpu_unlock_wpr_meta_pack(NULL, &out, &args) < 0);
	CHECK(gpu_unlock_wpr_meta_pack(meta, NULL, &args) < 0);
	args.signature_size = 0;
	CHECK(gpu_unlock_wpr_meta_pack(meta, &out, &args) < 0);
	args.signature_size = 0xfa00;
	args.radix_dma |= 1;
	CHECK(gpu_unlock_wpr_meta_pack(meta, &out, &args) < 0);
	args.radix_dma &= ~1ull;
	args.frts_size = 0x200000;
	CHECK(gpu_unlock_wpr_meta_pack(meta, &out, &args) < 0);
	args.frts_size = 0x100000;
	args.boot.image_size = 0x200000;
	CHECK(gpu_unlock_wpr_meta_pack(meta, &out, &args) < 0);
}

/* GA102's boot descriptor is the 84-byte v5 record. The 76-byte v4 record
 * belongs to Turing and is not accepted here. */
static void test_boot_desc(void)
{
	u8 v5[84] = { 0 }, v4[76] = { 0 };
	struct gpu_unlock_boot_desc out;

	put32(v5, 5);
	put32(v5 + 56, 1);
	put32(v5 + 76, 24576);
	/* valid (offset,length) pairs at words 1/3/8/10/12 */
	put32(v5 + 4, 0x100);   put32(v5 + 8, 0x1000);
	put32(v5 + 12, 0x1100); put32(v5 + 16, 0x200);
	put32(v5 + 32, 0x3000); put32(v5 + 36, 0x100);	/* word 8: manifest */
	put32(v5 + 40, 0x3100); put32(v5 + 44, 0x100);	/* word 10: data */
	put32(v5 + 48, 0x3200); put32(v5 + 52, 0x100);	/* word 12: code */
	CHECK_EQ(gpu_unlock_boot_desc_parse(v5, sizeof(v5), 24576, &out), 0);
	CHECK_EQ(out.image_size, 24576);
	CHECK_EQ(out.manifest_offset, 0x3000);
	CHECK_EQ(out.data_offset, 0x3100);
	CHECK_EQ(out.code_offset, 0x3200);

	CHECK_EQ(gpu_unlock_boot_desc_parse(v5, sizeof(v5), 0x1000, &out), -EINVAL);
	v5[0] = 4;
	CHECK_EQ(gpu_unlock_boot_desc_parse(v5, sizeof(v5), 24576, &out), -EINVAL);

	/* Turing's v4 monitor descriptor is gone with the Turing recipe. */
	put32(v4, 4);
	put32(v4 + 8, 1160);
	put32(v4 + 12, 1160);
	put32(v4 + 16, 16);
	CHECK_EQ(gpu_unlock_boot_desc_parse(v4, sizeof(v4), 4096, &out), -EINVAL);
}

static void test_radix_plan(void)
{
	struct gpu_unlock_radix_plan plan;

	CHECK_EQ(gpu_unlock_radix_plan(84ull << 20, &plan), 0);
	CHECK_EQ(plan.pages[3], 21504);
	CHECK_EQ(plan.pages[2], 42);
	CHECK_EQ(plan.pages[1], 1);
	CHECK_EQ(plan.pages[0], 1);
	CHECK_EQ(plan.table_pages, 44);
	CHECK_EQ(plan.table_bytes, 44ull << 12);
	CHECK_EQ(plan.data_bytes, 84ull << 20);
	CHECK_EQ(gpu_unlock_radix_plan(4096, &plan), 0);
	CHECK_EQ(plan.pages[3], 1);
	CHECK_EQ(gpu_unlock_radix_plan(0, &plan), -EINVAL);
	CHECK_EQ(gpu_unlock_radix_plan(1ull << 40, &plan), -ERANGE);
}

static void test_booter_patch_and_fuse(void)
{
	struct gpu_unlock_booter_hdr hdr = {
		.num_apps = 1, .num_sigs = 2, .sig_bytes = 768, .patch_loc = 0x100,
	};
	u8 image[0x400], sigs[768];

	memset(image, 0xaa, sizeof(image));
	memset(sigs, 0, sizeof(sigs));
	memset(sigs, 0x11, 384);
	memset(sigs + 384, 0x22, 384);

	CHECK_EQ(gpu_unlock_fuse_version(0), 0);
	CHECK_EQ(gpu_unlock_fuse_version(1), 1);
	CHECK_EQ(gpu_unlock_fuse_version(2), 2);
	CHECK_EQ(gpu_unlock_fuse_version(4), 3);
	CHECK_EQ(gpu_unlock_fuse_version(0x10000), 0);	/* masked to 16 bits */

	CHECK_EQ(gpu_unlock_booter_patch(image, sizeof(image), &hdr, sigs, 768, 0), 0);
	CHECK_EQ(image[0x100], 0x22);	/* fuse 0 selects the last signature */
	CHECK_EQ(gpu_unlock_booter_patch(image, sizeof(image), &hdr, sigs, 768, 1), 0);
	CHECK_EQ(image[0x100], 0x11);
	CHECK(gpu_unlock_booter_patch(image, sizeof(image), &hdr, sigs, 768, 2) < 0);
	CHECK(gpu_unlock_booter_patch(image, 0x100, &hdr, sigs, 768, 0) < 0);
	hdr.sig_bytes = 769;
	CHECK(gpu_unlock_booter_patch(image, sizeof(image), &hdr, sigs, 769, 0) < 0);

	{
		u32 off = 0;

		CHECK_EQ(gpu_unlock_fwsec_sig_offset(0x7, 2, 384, &off), 0);
		CHECK_EQ(off, 768);	/* versions 0 and 1 precede it */
		CHECK_EQ(gpu_unlock_fwsec_sig_offset(1, 0, 384, &off), 0);
		CHECK_EQ(off, 0);
		CHECK(gpu_unlock_fwsec_sig_offset(1, 1, 384, &off) < 0);
		CHECK(gpu_unlock_fwsec_sig_offset(1, 0, 0, &off) < 0);
		CHECK(gpu_unlock_fwsec_sig_offset(1, 0, 384, NULL) < 0);
	}
}

static void test_elf_section(void)
{
	u8 elf[0x300] = { 0 };
	struct gpu_unlock_span span = { 0 };

	/* ELF64, little endian, ET_EXEC, x86-64, 3 sections, shstrtab last. */
	elf[0] = 0x7f; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
	elf[4] = 2; elf[5] = 1; elf[6] = 1;
	put32(elf + 20, 1);
	put16(elf + 52, 64);
	put64(elf + 40, 0x40);		/* shoff */
	put16(elf + 58, 64);		/* shentsize */
	put16(elf + 60, 3);		/* shnum */
	put16(elf + 62, 2);		/* shstrndx */
	put64(elf + 0x40 + 64 + 24, 0x100);	/* section 1 offset */
	put64(elf + 0x40 + 64 + 32, 0x40);	/* section 1 size */
	put32(elf + 0x40 + 64, 1);		/* section 1 name -> ".fwimage" */
	put64(elf + 0x40 + 128 + 24, 0x200);	/* strtab offset */
	put64(elf + 0x40 + 128 + 32, 10);	/* strtab size */
	memcpy(elf + 0x200, "\0.fwimage\0", 10);
	memcpy(elf + 0x100, "payload!", 8);

	CHECK_EQ(gpu_unlock_elf_section(elf, sizeof(elf), ".fwimage", &span), 0);
	CHECK_EQ(span.offset, 0x100);
	CHECK_EQ(span.size, 0x40);
	CHECK_EQ(gpu_unlock_elf_section(elf, sizeof(elf), ".fwsignature_ga10x", &span), -ENOENT);
	CHECK(gpu_unlock_elf_section(elf, sizeof(elf), ".fwimage", NULL) < 0);
	CHECK(gpu_unlock_elf_section(elf, 0x80, ".fwimage", &span) < 0);
	put16(elf + 60, 0);
	CHECK(gpu_unlock_elf_section(elf, sizeof(elf), ".fwimage", &span) < 0);
}

static void test_gfw_assess(void)
{
	struct gpu_unlock_gfw_sample s = {
		.config_ok = true, .plm = 1, .boot = 0xff, .cpuctl = 0x10,
	};

	CHECK_EQ(gpu_unlock_gfw_assess(&s), 0);
	s.boot = 0xfe;
	CHECK_EQ(gpu_unlock_gfw_assess(&s), -EAGAIN);
	s.boot = 0xff;
	s.plm = 0;
	CHECK_EQ(gpu_unlock_gfw_assess(&s), -EAGAIN);
	s.plm = 1;
	s.cpuctl = 0;
	CHECK_EQ(gpu_unlock_gfw_assess(&s), -EAGAIN);
	s.cpuctl = 0x10;
	s.config_ok = false;
	CHECK_EQ(gpu_unlock_gfw_assess(&s), -ENODEV);
	s.config_ok = true;
	s.plm = 0xffffffff;
	CHECK_EQ(gpu_unlock_gfw_assess(&s), -ENODEV);
	CHECK_EQ(gpu_unlock_gfw_assess(NULL), -ENODEV);

	CHECK_EQ(gpu_unlock_command_restore(0x6, 0x2), 0x6);
	CHECK_EQ(gpu_unlock_command_restore(0x2, 0x7), 0x3);
	CHECK(gpu_unlock_pmcsr_d0(0x0));
	CHECK(!gpu_unlock_pmcsr_d0(0x3));
}

static void test_vbios_rejects_garbage(void)
{
	struct gpu_unlock_fwsec fw;
	u8 rom[64];

	memset(rom, 0xff, sizeof(rom));
	memset(&fw, 0x5a, sizeof(fw));
	CHECK(gpu_unlock_vbios_fwsec(rom, sizeof(rom), &fw) < 0);
	memset(&fw, 0, sizeof(fw));
	CHECK(gpu_unlock_vbios_fwsec(rom, 1, &fw) < 0);
	CHECK(gpu_unlock_vbios_fwsec(NULL, sizeof(rom), &fw) < 0);
	CHECK(gpu_unlock_vbios_fwsec(rom, sizeof(rom), NULL) < 0);
}

static void test_error_reason(void)
{
	CHECK(strcmp(gpu_unlock_error_reason(0), "ok") == 0);
	CHECK(strcmp(gpu_unlock_error_reason(-EBUSY), "driver already bound") == 0);
	CHECK(strcmp(gpu_unlock_error_reason(-ENODEV), "device not supported or chip mismatch") == 0);
	CHECK(strcmp(gpu_unlock_error_reason(-ENOENT), "firmware missing") == 0);
	CHECK(strcmp(gpu_unlock_error_reason(-EALREADY), "already unlocked") == 0);
	CHECK(strcmp(gpu_unlock_error_reason(-1234), "error") == 0);
}

/* The three states a reader can see, and the truncation contract: never
 * write past size, always NUL-terminate, return the bytes written.
 */
static void test_status_head(void)
{
	char buf[256];
	size_t n;

	n = gpu_unlock_status_head(buf, sizeof(buf), NULL, 0, 0);
	CHECK(strstr(buf, "status: disabled") != NULL);
	CHECK(strstr(buf, "reason: targets parameter not set") != NULL);
	CHECK_EQ(n, strlen(buf));

	n = gpu_unlock_status_head(buf, sizeof(buf), "", 0, 0);
	CHECK(strstr(buf, "status: disabled") != NULL);

	gpu_unlock_status_head(buf, sizeof(buf), "all", 0, 0);
	CHECK(strstr(buf, "status: idle") != NULL);
	CHECK(strstr(buf, "targets: all") != NULL);

	gpu_unlock_status_head(buf, sizeof(buf), "all", 2, 2);
	CHECK(strstr(buf, "status: patched") != NULL);
	CHECK(strstr(buf, "cards: 2/2 unlocked") != NULL);

	gpu_unlock_status_head(buf, sizeof(buf), "all", 2, 1);
	CHECK(strstr(buf, "status: partial") != NULL);
	CHECK(strstr(buf, "cards: 1/2 unlocked") != NULL);

	gpu_unlock_status_head(buf, sizeof(buf), "all", 1, 0);
	CHECK(strstr(buf, "status: failed") != NULL);

	/* truncated: no overflow, terminated, and it stops growing */
	{
		char small[32];

		memset(small, 0x7f, sizeof(small));
		n = gpu_unlock_status_head(small, 16, "all", 3, 3);
		CHECK(n <= 15);
		CHECK_EQ(small[n], '\0');
		CHECK_EQ(small[16], 0x7f);	/* canary untouched */
	}
}

static void test_status_card(void)
{
	const struct gpu_unlock_status_card ok = {
		.pci_name = "0000:01:00.0", .family = "GA102/GA103/GA104/GA106/GA107",
		.driver = "nvidia", .vendor = 0x10de, .device = 0x2208,
		.unlocked = true, .error = 0,
	};
	const struct gpu_unlock_status_card bad = {
		.pci_name = "0000:02:00.0", .family = "GA102/GA103/GA104/GA106/GA107",
		.driver = "none", .vendor = 0x10de, .device = 0x2488,
		.unlocked = false, .error = -EBUSY,
	};
	char buf[256];
	size_t n;

	n = gpu_unlock_status_card(buf, sizeof(buf), 0, &ok);
	CHECK(strstr(buf, "0000:01:00.0: patched") != NULL);
	CHECK(strstr(buf, "10de:2208") != NULL);
	CHECK(strstr(buf, "driver: nvidia") != NULL);
	CHECK_EQ(n, strlen(buf));

	n = gpu_unlock_status_card(buf, sizeof(buf), 0, &bad);
	CHECK(strstr(buf, "0000:02:00.0: failed (-16: driver already bound") != NULL);
	CHECK(strstr(buf, "driver: none") != NULL);
	CHECK_EQ(n, strlen(buf));

	/* appending two lines keeps both */
	n = gpu_unlock_status_card(buf, sizeof(buf), 0, &ok);
	n = gpu_unlock_status_card(buf, sizeof(buf), n, &bad);
	CHECK(strstr(buf, "patched") != NULL);
	CHECK(strstr(buf, "failed") != NULL);
	CHECK_EQ(n, strlen(buf));
}

int main(void)
{
	test_cards_are_ampere_only();
	test_ga102_recipe();
	test_layout_ga102();
	test_wpr_meta_pack();
	test_boot_desc();
	test_radix_plan();
	test_booter_patch_and_fuse();
	test_elf_section();
	test_gfw_assess();
	test_vbios_rejects_garbage();
	test_ampere_device_ids();
	test_error_reason();
	test_status_head();
	test_status_card();

	if (failures) {
		fprintf(stderr, "%u of %u checks failed\n", failures, checks);
		return 1;
	}
	printf("%u checks passed\n", checks);
	return 0;
}
