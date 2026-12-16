/*
 * hatest: a source of short-lived high-order atomic page allocations, for measuring what the
 * high-atomic reserve of Linux 4.4 does on a small machine.
 *
 * A timer (softirq context) allocates "burst" blocks per tick with GFP_ATOMIC, the order cycling
 * through the bits of "orders", keeps each block until its slot in a ring of "hold" slots comes
 * round again, then frees it. It counts attempts, successes and failures per order.
 * This is the method of the commit that introduced the reserve (0aaa29a56e4f: a script allocating
 * order-3 pages with GFP_ATOMIC while a workload runs), scaled down to a 60 MB machine.
 *
 * All the blocks of a tick are allocated before the old ones are freed, so a request is never
 * served by the block this module has just given back. For every attempt the module also notes
 * whether free memory was at or below the "low" mark (the request then takes the slow path, the
 * only one that creates or uses the reserve), and for every failure whether free memory was at
 * the floor of atomic requests (a failure by watermark, not by fragmentation).
 * The period is jittered (ms/2 .. 3ms/2) so that it does not lock to the frame period. HZ is 100:
 * a period under 10 ms is 10 ms.
 *
 *   insmod hatest.ko [period_ms=100] [orders=0x0e] [hold=8] [burst=1] [warn=0]
 *   cat /proc/hatest          counters
 *   echo 0 > /proc/hatest     zero the counters
 *   rmmod hatest              frees everything it holds
 * Nothing is written to flash; a reboot removes it.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/gfp.h>
#include <linux/mm.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/mmzone.h>
#include <linux/vmstat.h>
#include <linux/random.h>

#define HT_MAXORDER 4
#define HT_MAXHOLD 64
#define HT_MAXBURST 16

static unsigned int period_ms = 100;
module_param(period_ms, uint, 0644);
MODULE_PARM_DESC(period_ms, "milliseconds between ticks");
static unsigned int orders = 0x0e;
module_param(orders, uint, 0644);
MODULE_PARM_DESC(orders, "bit mask of the orders to allocate, bit n = order n, n <= 4");
static unsigned int hold = 8;
module_param(hold, uint, 0444);
MODULE_PARM_DESC(hold, "blocks kept at a time, 1..64");
static unsigned int burst = 1;
module_param(burst, uint, 0644);
MODULE_PARM_DESC(burst, "allocations per tick, 1..16");
static unsigned int warn;
module_param(warn, uint, 0644);
MODULE_PARM_DESC(warn, "1: let the kernel print its page allocation failure report");

static struct {
	struct page *page;
	unsigned int order;
} ring[HT_MAXHOLD];
static unsigned int ring_pos;
static unsigned int cur_order;
static unsigned long n_try[HT_MAXORDER + 1], n_ok[HT_MAXORDER + 1], n_fail[HT_MAXORDER + 1];
static unsigned long n_low[HT_MAXORDER + 1];		/* attempts made with free memory at or below low */
static unsigned long n_fail_low[HT_MAXORDER + 1];	/* of those, failed */
static unsigned long n_fail_wm[HT_MAXORDER + 1];	/* failures with free memory at the atomic floor */
static unsigned long n_ticks, first_resv_tick, max_resv;
static long min_free = LONG_MAX;
static struct zone *ht_zone;
static struct timer_list ht_timer;
static bool ht_stop;

static long ht_atomic_floor(void)
{
	long m = min_wmark_pages(ht_zone);

	m -= m / 2;	/* ALLOC_HIGH */
	m -= m / 4;	/* ALLOC_HARDER */
	return m;
}

static void ht_tick(unsigned long data)
{
	unsigned int b, i, o, n = burst, mask = orders & ((1U << (HT_MAXORDER + 1)) - 1);
	gfp_t gfp = GFP_ATOMIC | (warn ? 0 : __GFP_NOWARN);
	unsigned int ms = period_ms;
	struct page *got[HT_MAXBURST];
	unsigned int got_order[HT_MAXBURST];
	unsigned long resv;
	long free;
	bool low;

	n_ticks++;
	if (n > HT_MAXBURST)
		n = HT_MAXBURST;
	if (n > hold)
		n = hold;
	if (!mask)
		n = 0;
	/* first all the allocations of the tick ... */
	for (b = 0; b < n; b++) {
		for (i = 0; i <= HT_MAXORDER; i++) {
			cur_order = (cur_order + 1) % (HT_MAXORDER + 1);
			if (mask & (1U << cur_order))
				break;
		}
		o = cur_order;
		free = zone_page_state(ht_zone, NR_FREE_PAGES);
		resv = ht_zone->nr_reserved_highatomic;
		if (free < min_free)
			min_free = free;
		low = free - (long)resv - ((1L << o) - 1) <= (long)low_wmark_pages(ht_zone);
		n_try[o]++;
		if (low)
			n_low[o]++;
		got[b] = alloc_pages(gfp, o);
		got_order[b] = o;
		if (got[b]) {
			n_ok[o]++;
		} else {
			n_fail[o]++;
			if (low)
				n_fail_low[o]++;
			if (free - ((1L << o) - 1) <= ht_atomic_floor())
				n_fail_wm[o]++;
		}
	}
	/* ... then the oldest blocks go and the new ones take their slots */
	for (b = 0; b < n; b++) {
		if (ring[ring_pos].page)
			__free_pages(ring[ring_pos].page, ring[ring_pos].order);
		ring[ring_pos].page = got[b];
		ring[ring_pos].order = got_order[b];
		ring_pos = (ring_pos + 1) % hold;
	}
	resv = ht_zone->nr_reserved_highatomic;
	if (resv && !first_resv_tick)
		first_resv_tick = n_ticks;
	if (resv > max_resv)
		max_resv = resv;
	if (ms < 1)
		ms = 1;
	ms = ms / 2 + prandom_u32() % ms;
	if (!ht_stop)
		mod_timer(&ht_timer, jiffies + max(1UL, msecs_to_jiffies(ms)));
}

static int ht_show(struct seq_file *m, void *v)
{
	unsigned int o, held = 0, held_pages = 0, i;

	for (i = 0; i < hold; i++) {
		/* racy against the timer, good enough for a gauge */
		struct page *p = ring[i].page;

		if (p) {
			held++;
			held_pages += 1U << ring[i].order;
		}
	}
	seq_printf(m, "ticks %lu period_ms %u orders 0x%x hold %u burst %u held %u held_pages %u\n",
		   n_ticks, period_ms, orders, hold, burst, held, held_pages);
	seq_printf(m, "zone %s free %lu min %lu low %lu high %lu floor %ld reserved %lu max_reserved %lu first_reserved_tick %lu min_free %ld\n",
		   ht_zone->name, zone_page_state(ht_zone, NR_FREE_PAGES), min_wmark_pages(ht_zone),
		   low_wmark_pages(ht_zone), high_wmark_pages(ht_zone), ht_atomic_floor(),
		   ht_zone->nr_reserved_highatomic, max_resv, first_resv_tick,
		   min_free == LONG_MAX ? -1 : min_free);
	for (o = 0; o <= HT_MAXORDER; o++)
		seq_printf(m, "order %u try %lu ok %lu fail %lu low %lu fail_low %lu fail_wm %lu\n",
			   o, n_try[o], n_ok[o], n_fail[o], n_low[o], n_fail_low[o], n_fail_wm[o]);
	return 0;
}

static int ht_open(struct inode *inode, struct file *file)
{
	return single_open(file, ht_show, NULL);
}

static ssize_t ht_write(struct file *file, const char __user *buf, size_t len, loff_t *off)
{
	unsigned int o;

	/* races with the timer; in a run take differences of readings instead */
	for (o = 0; o <= HT_MAXORDER; o++)
		n_try[o] = n_ok[o] = n_fail[o] = n_low[o] = n_fail_low[o] = n_fail_wm[o] = 0;
	return len;
}

static const struct file_operations ht_fops = {
	.owner = THIS_MODULE,
	.open = ht_open,
	.read = seq_read,
	.write = ht_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init ht_init(void)
{
	int i;

	if (hold < 1 || hold > HT_MAXHOLD)
		return -EINVAL;
	for (i = 0; i < MAX_NR_ZONES; i++)
		if (populated_zone(&NODE_DATA(0)->node_zones[i])) {
			ht_zone = &NODE_DATA(0)->node_zones[i];
			break;
		}
	if (!ht_zone)
		return -ENODEV;
	if (!proc_create("hatest", 0644, NULL, &ht_fops))
		return -ENOMEM;
	setup_timer(&ht_timer, ht_tick, 0);
	mod_timer(&ht_timer, jiffies + HZ);
	pr_info("hatest: period_ms=%u orders=0x%x hold=%u burst=%u; zone %s, %lu pages managed\n",
		period_ms, orders, hold, burst, ht_zone->name, ht_zone->managed_pages);
	return 0;
}

static void __exit ht_exit(void)
{
	unsigned int i;

	ht_stop = true;
	del_timer_sync(&ht_timer);
	remove_proc_entry("hatest", NULL);
	for (i = 0; i < HT_MAXHOLD; i++)
		if (ring[i].page)
			__free_pages(ring[i].page, ring[i].order);
	pr_info("hatest: unloaded\n");
}

module_init(ht_init);
module_exit(ht_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Short-lived high-order atomic allocations for testing the high-atomic reserve");
