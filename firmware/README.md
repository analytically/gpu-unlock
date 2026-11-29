# Pinned 610.43.03 firmware

`make inputs` downloads the two NVIDIA inputs into the cache.
`make firmware` runs `extract_gsp.py` for the GA10x GSP ELF and the NVIDIA
license, and `extract_boot_assets.py` for the GA102 signed SEC2 Booter bundle
and the GA10x GSP boot image and descriptor. Four files in total.
Extracted NVIDIA bytes are unchanged.

The payload is ordinary source code: the V67 call table in
`kernel/gpu_unlock/recipes.c`, built per write by `payload.c`. There is no
generator, no external `dmem.bin` override, and no reference image on disk.

The SEC2 Booter executes on Falcon and loads the separate GSP boot image:
`gsp_ga10x.bin`, whose `.fwsignature_ga10x` section carries the stock
signatures. The card's family selects its GSP assets once, separately from the
register tables.

Python 3, zstd, and the pinned inputs are sufficient for extraction.
See [NOTICE.md](NOTICE.md) for provenance and licensing.
