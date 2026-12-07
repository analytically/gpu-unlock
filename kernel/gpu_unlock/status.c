// SPDX-License-Identifier: GPL-2.0-only
/* The read-only status knob. Formatting lives here, not in main.c, so every
 * state a reader can see is exercised by the host tests. */
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#else
#include <errno.h>
#endif

#include "diagnostic.h"
#include "status.h"

const char *gpu_unlock_error_reason(int error)
{
	switch (error) {
	case 0:
		return "ok";
	case -EBUSY:
		return "driver already bound";
	case -ENODEV:
		return "device not supported or chip mismatch";
	case -ENOENT:
		return "firmware missing";
	case -EINVAL:
		return "invalid parameters or payload";
	case -ENOMEM:
		return "out of memory";
	case -EIO:
		return "I/O error";
	case -ETIMEDOUT:
		return "timeout";
	case -EALREADY:
		return "already unlocked";
	case -ERANGE:
		return "register out of range";
	case -ENXIO:
		return "not bound to nvidia";
	default:
		return "error";
	}
}

/* Bounded append: truncates instead of overrunning, keeps the string
 * terminated, and never returns a length at or past size. */
static size_t append(char *buf, size_t size, size_t len, const char *text)
{
	size_t n;

	if (!buf || !size)
		return 0;
	if (len >= size)
		return size - 1;
	n = strlen(text);
	if (n > size - 1 - len)
		n = size - 1 - len;
	memcpy(buf + len, text, n);
	len += n;
	buf[len] = '\0';
	return len;
}

size_t gpu_unlock_status_head(char *buf, size_t size, const char *targets,
			      unsigned int cards, unsigned int unlocked)
{
	char line[128];
	size_t len = 0;

	if (!buf || !size)
		return 0;
	buf[0] = '\0';
	if (!targets || !*targets) {
		len = append(buf, size, len, "status: disabled\n");
		len = append(buf, size, len, "targets: <none>\n");
		return append(buf, size, len, "reason: targets parameter not set\n");
	}
	if (!cards) {
		len = append(buf, size, len, "status: idle\ntargets: ");
		len = append(buf, size, len, targets);
		return append(buf, size, len, "\nreason: no matching supported cards found\n");
	}
	snprintf(line, sizeof(line), "status: %s\n",
		 unlocked == cards ? "patched" : unlocked ? "partial" : "failed");
	len = append(buf, size, len, line);
	len = append(buf, size, len, "targets: ");
	len = append(buf, size, len, targets);
	len = append(buf, size, len, "\n");
	snprintf(line, sizeof(line), "cards: %u/%u unlocked\n", unlocked, cards);
	return append(buf, size, len, line);
}

size_t gpu_unlock_status_card(char *buf, size_t size, size_t len,
			      const struct gpu_unlock_status_card *card)
{
	char line[192];

	if (!buf || !size)
		return 0;
	if (!card)
		return len < size ? len : size - 1;
	if (card->unlocked)
		snprintf(line, sizeof(line), "%s: patched (%s, %04x:%04x, driver: %s)\n",
			 card->pci_name, card->family, card->vendor, card->device,
			 card->driver);
	else
		snprintf(line, sizeof(line), "%s: failed (%d: %s, %s, %04x:%04x, driver: %s)\n",
			 card->pci_name, card->error, gpu_unlock_error_reason(card->error),
			 card->family, card->vendor, card->device, card->driver);
	return append(buf, size, len, line);
}
