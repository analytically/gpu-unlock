/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GPU_UNLOCK_STATUS_H
#define GPU_UNLOCK_STATUS_H

#include "prep_610.h"

/* One card as the status knob reports it. Plain data, so the formatting stays
 * free of kernel state and the tests can run it on the host. */
struct gpu_unlock_status_card {
	const char *pci_name;
	const char *family;
	const char *driver;
	unsigned int vendor;
	unsigned int device;
	bool unlocked;
	int error;
};

/* Writes "status:/targets:/cards:" and returns the bytes written, nothing
 * past size and always NUL-terminated. Same for the per-card line, appended
 * at len, so the caller can build the body without allocating. */
size_t gpu_unlock_status_head(char *buf, size_t size, const char *targets,
			      unsigned int cards, unsigned int unlocked);
size_t gpu_unlock_status_card(char *buf, size_t size, size_t len,
			      const struct gpu_unlock_status_card *card);

const char *gpu_unlock_error_reason(int error);

#endif
