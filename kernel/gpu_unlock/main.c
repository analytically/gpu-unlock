// SPDX-License-Identifier: GPL-2.0-only
#include <linux/async.h>
#include <linux/init.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/version.h>
#include <linux/pci.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>

#include "unlock_610.h"
#include "recipes.h"
#include "status.h"

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 14, 0)
#define GU_MATTR_CONST const
#else
#define GU_MATTR_CONST
#endif

static char *targets;
module_param(targets, charp, 0444);
MODULE_PARM_DESC(targets, "\"all\" or comma-separated PCI addresses of supported Ampere cards to unlock");

static bool resume = true;
module_param(resume, bool, 0644);
MODULE_PARM_DESC(resume, "Unlock the cards again after resume from suspend, which powers them off (default: on)");

/* A target card. Every matched card stays listed, with a reference, so the
 * status knob can report its state and unlocked cards are unlocked again after
 * each resume. */
struct card {
	struct list_head node;
	struct gu_device device;
	/* 0 when unlocked; negative errno when the last attempt failed. */
	int state;
	bool prepared;
};

static LIST_HEAD(cards);
static ASYNC_DOMAIN_EXCLUSIVE(unlock_domain);
static struct gpu_unlock_610_shared shared;
static bool pm_registered;
static bool status_created;

/* Read-only view of what this boot did, one card per line. The card list never
 * changes once this file is published, and each card's state is snapshotted
 * once so header counts and card lines always agree. */
static ssize_t status_show(GU_MATTR_CONST struct module_attribute *mattr,
			   struct module_kobject *mk, char *buf)
{
	struct gpu_unlock_status_card line;
	struct card *card;
	int stack_states[16], *states = stack_states;
	unsigned int total = 0, unlocked = 0, i = 0;
	size_t len;

	list_for_each_entry(card, &cards, node)
		total++;
	if (total > ARRAY_SIZE(stack_states)) {
		states = kcalloc(total, sizeof(*states), GFP_KERNEL);
		if (!states)
			return -ENOMEM;
	}
	list_for_each_entry(card, &cards, node) {
		states[i] = READ_ONCE(card->state);
		if (!states[i])
			unlocked++;
		i++;
	}
	len = gpu_unlock_status_head(buf, PAGE_SIZE, targets, total, unlocked);
	i = 0;
	list_for_each_entry(card, &cards, node) {
		struct pci_dev *pdev = card->device.pdev;

		line = (struct gpu_unlock_status_card) {
			.pci_name = pci_name(pdev),
			.family = card->device.recipe->family->name,
			.vendor = pdev->vendor,
			.device = pdev->device,
			.unlocked = !states[i],
			.error = states[i],
		};
		i++;
		pci_dev_lock(pdev);
		line.driver = pdev->driver ? pdev->driver->name : "none";
		len = gpu_unlock_status_card(buf, PAGE_SIZE, len, &line);
		pci_dev_unlock(pdev);
	}
	if (states != stack_states)
		kfree(states);
	return len;
}

static struct module_attribute status_attr = {
	.attr = { .name = "status", .mode = 0444 },
	.show = status_show,
};

/* The next supported NVIDIA card after from, like pci_get_device(). */
static struct pci_dev *next_supported(struct pci_dev *from, const struct gu_card **recipe)
{
	struct pci_dev *pdev = from;

	while ((pdev = pci_get_device(PCI_VENDOR_ID_NVIDIA, PCI_ANY_ID, pdev)))
		if ((*recipe = gu_card_find(pdev->device)))
			return pdev;
	return NULL;
}

/* At boot, before nvidia binds the card. Runs concurrently for each card. */
static void unlock_one(void *data, async_cookie_t cookie)
{
	struct card *card = data;
	struct pci_dev *pdev = card->device.pdev;
	const char *driver = NULL;
	int ret;

	pci_dev_lock(pdev);
	driver = pdev->driver ? pdev->driver->name : NULL;
	ret = pdev->driver ? -EBUSY : gpu_unlock_610_unlock(&card->device, &shared, false);
	pci_dev_unlock(pdev);
	WRITE_ONCE(card->state, ret);
	if (!ret)
		pci_info(pdev, "gpu_unlock: patching successful, card unlocked (%s)\n",
			 card->device.recipe->family->name);
	else if (ret == -EBUSY)
		pci_err(pdev, "gpu_unlock: patching failed: driver \"%s\" already bound\n",
			driver ? driver : "unknown");
	else
		pci_err(pdev, "gpu_unlock: patching failed (%d: %s)\n", ret,
			gpu_unlock_error_reason(ret));
}

/* After resume, before nvidia resumes the card it suspended. Losing power in
 * suspend to RAM reset the selectors. Runs concurrently for each card. */
static void unlock_again(void *data, async_cookie_t cookie)
{
	struct card *card = data;
	struct pci_dev *pdev = card->device.pdev;
	bool nvidia;
	int ret = 0;

	pci_dev_lock(pdev);
	nvidia = pdev->driver && !strcmp(pdev->driver->name, "nvidia");
	if (nvidia)
		ret = gpu_unlock_610_unlock(&card->device, &shared, true);
	pci_dev_unlock(pdev);
	if (!nvidia) {
		WRITE_ONCE(card->state, -ENXIO);
		pci_info(pdev, "gpu_unlock: not bound to nvidia, left as is after resume\n");
		return;
	}
	if (ret == -EALREADY) {
		pci_info(pdev, "gpu_unlock: still unlocked after resume\n");
		return;
	}
	WRITE_ONCE(card->state, ret);
	if (ret)
		pci_err(pdev, "gpu_unlock: patching after resume failed (%d: %s)\n", ret,
			gpu_unlock_error_reason(ret));
	else
		pci_info(pdev, "gpu_unlock: patching successful, unlocked again after resume\n");
}

/* Prepare all selected firmware families, then run the ready cards concurrently. */
static void unlock_cards(async_func_t unlock)
{
	struct card *card;
	int ret;

	list_for_each_entry(card, &cards, node) {
		/* A card that failed at boot is not retried after a resume. */
		if (unlock == unlock_again && READ_ONCE(card->state))
			continue;
		ret = gpu_unlock_610_load_shared(&card->device, &shared);
		card->prepared = !ret;
		if (ret) {
			WRITE_ONCE(card->state, ret);
			pci_err(card->device.pdev, "gpu_unlock: firmware load failed (%d: %s)\n",
				ret, gpu_unlock_error_reason(ret));
		}
	}
	/* Publish the completed cache only after every selected family is prepared. */
	list_for_each_entry(card, &cards, node) {
		if (card->prepared && (unlock != unlock_again || !READ_ONCE(card->state)))
			async_schedule_domain(unlock, card, &unlock_domain);
	}
	async_synchronize_full_domain(&unlock_domain);
	gpu_unlock_610_release_shared(&shared);
}

static void drop_card(struct card *card)
{
	list_del(&card->node);
	pci_dev_put(card->device.pdev);
	kfree(card);
}

/* nvidia resumes its cards from its own notifier, at the default priority 0,
 * once this returns: every card must be finished by then. */
static int gpu_unlock_pm_notify(struct notifier_block *nb, unsigned long event, void *unused)
{
	if (event == PM_POST_SUSPEND && READ_ONCE(resume))
		unlock_cards(unlock_again);
	return NOTIFY_DONE;
}

static struct notifier_block pm_nb = {
	.notifier_call = gpu_unlock_pm_notify,
	.priority = 1,
};

/* True when the comma-separated targets list names this PCI device. */
static bool listed(const char *name)
{
	const char *entry, *end;

	for (entry = targets; *entry; entry = *end ? end + 1 : end) {
		end = strchrnul(entry, ',');
		if (strlen(name) == end - entry && !strncasecmp(name, entry, end - entry))
			return true;
	}
	return false;
}

static void report_unmatched(void)
{
	const char *entry, *end;
	struct card *card;
	bool matched;

	for (entry = targets; *entry; entry = *end ? end + 1 : end) {
		end = strchrnul(entry, ',');
		matched = false;
		list_for_each_entry(card, &cards, node) {
			const char *name = pci_name(card->device.pdev);

			if (strlen(name) == end - entry && !strncasecmp(name, entry, end - entry)) {
				matched = true;
				break;
			}
		}
		if (!matched)
			pr_err("gpu_unlock: no supported card at \"%.*s\"\n",
			       (int)(end - entry), entry);
	}
}

static int __init gpu_unlock_init(void)
{
	struct pci_dev *pdev = NULL;
	struct card *card;
	const struct gu_card *recipe;
	bool all, enumerated = true;
	unsigned int total = 0, unlocked = 0;

	/* Loaded ahead of nvidia on every boot; the command line is the opt-in. */
	if (!targets || !*targets)
		goto publish_status;
	all = !strcmp(targets, "all");
	while ((pdev = next_supported(pdev, &recipe))) {
		if (!all && !listed(pci_name(pdev)))
			continue;
		card = kzalloc(sizeof(*card), GFP_KERNEL);
		if (!card) {
			pci_err(pdev, "gpu_unlock: card allocation failed\n");
			enumerated = false;
			pci_dev_put(pdev);
			break;
		}
		card->device.pdev = pci_dev_get(pdev);
		card->device.recipe = recipe;
		card->state = -EAGAIN;
		list_add_tail(&card->node, &cards);
	}
	if (!all && enumerated)
		report_unmatched();
	/* nvidia loads once this returns: every card must be finished by then. */
	unlock_cards(unlock_one);
	/* A failed card stays listed: dropping it would hide the reason from the
	 * status knob, and nothing retries it after this boot. */
	list_for_each_entry(card, &cards, node) {
		total++;
		if (!READ_ONCE(card->state))
			unlocked++;
	}
	if (total && unlocked == total)
		pr_info("gpu_unlock: patching completed: %u card(s) unlocked\n", unlocked);
	else if (unlocked)
		pr_warn("gpu_unlock: patching completed with errors: %u of %u card(s) unlocked\n",
			unlocked, total);
	else if (total)
		pr_err("gpu_unlock: patching unsuccessful: %u card(s) failed\n", total);
	else
		pr_warn("gpu_unlock: no supported card matches targets=\"%s\"\n", targets);
	if (unlocked) {
		register_pm_notifier(&pm_nb);
		pm_registered = true;
	}
publish_status:
	/* Publish only after the card list and boot run are final. */
	if (!sysfs_create_file(&THIS_MODULE->mkobj.kobj, &status_attr.attr))
		status_created = true;
	return 0;
}

static void __exit gpu_unlock_exit(void)
{
	struct card *card, *next;

	if (status_created)
		sysfs_remove_file(&THIS_MODULE->mkobj.kobj, &status_attr.attr);
	if (pm_registered)
		unregister_pm_notifier(&pm_nb);
	list_for_each_entry_safe(card, next, &cards, node)
		drop_card(card);
}

module_init(gpu_unlock_init);
module_exit(gpu_unlock_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Ampere pre-driver hardware unlock");
MODULE_VERSION("2.0.0");
