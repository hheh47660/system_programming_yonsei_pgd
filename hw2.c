#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>   /* for_each_process */
#include <linux/sched/mm.h>       /* get_task_mm, mmput */
#include <linux/mm.h>             /* mmap_read_lock, find_vma, VMA */
#include <linux/pgtable.h>        /* pgd_offset, p4d_offset, pud_offset, pmd_offset, pte_offset_map */
#include <linux/timekeeping.h>    /* ktime_get_boottime_seconds */
#include <linux/math64.h>         /* div_u64 */
#include <asm/page.h>             /* PAGE_SIZE, PAGE_SHIFT */

#define PROC_NAME "hw2"
#define STUDENT_ID "2026848368"
#define STUDENT_NAME "Simone Rea"
#define SECONDS_TO_ELAPSE 10
#define NUMBER_OF_TRACKS 5

MODULE_AUTHOR("Simone, Rea");
MODULE_LICENSE("GPL");

/* Never copy struct task_struct; store only extracted values */
struct trace_data {
	int sample_num;
	pid_t pid;
	char comm[TASK_COMM_LEN];
	u64 start_time_sec;
	u64 collection_uptime_sec;
	unsigned long pgd_base;
	/* Add Code, Data, Heap, Stack bounds and page table walk fields here */
};

static DEFINE_MUTEX(data_lock);
struct _info {
	struct trace_data tracks[NUMBER_OF_TRACKS];
	int count;         /* Number of currently stored traces (0..5) */
	int total_samples; /* Monotonic sample counter */
} info;

static void routine(struct work_struct *work);
static DECLARE_DELAYED_WORK(my_work, routine);

static void *hello_seq_start(struct seq_file *s, loff_t *pos)
{
	static unsigned long counter = 0;
	if (*pos == 0)
		return &counter;
	*pos = 0;
	return NULL;
}

static void *hello_seq_next(struct seq_file *s, void *v, loff_t *pos)
{
	unsigned long *tmp_v = (unsigned long *)v;
	(*tmp_v)++;
	(*pos)++;
	return NULL;
}

static void hello_seq_stop(struct seq_file *s, void *v)
{
	/* Nothing to do */
}

/* Shift traces left when buffer is full and append the newest trace */
static void push_track(struct trace_data *new_trace)
{
	if (info.count < NUMBER_OF_TRACKS) {
		info.tracks[info.count] = *new_trace;
		info.count++;
	} else {
		memmove(&info.tracks[0], &info.tracks[1],
			(NUMBER_OF_TRACKS - 1) * sizeof(struct trace_data));
		info.tracks[NUMBER_OF_TRACKS - 1] = *new_trace;
	}
}

static void routine(struct work_struct *work)
{
	struct task_struct *p, *latest_task = NULL;
	struct mm_struct *mm;
	struct trace_data tmp;

	rcu_read_lock();
	/* Compare thread-group leaders by full-precision start time, breaking ties by larger PID */
	for_each_process(p) {
		/* Exclude kernel threads and tasks without a user address space */
		if ((p->flags & PF_KTHREAD) || !p->mm)
			continue;

		if (!latest_task ||
		    p->start_boottime > latest_task->start_boottime ||
		    (p->start_boottime == latest_task->start_boottime && p->pid > latest_task->pid)) {
			latest_task = p;
		}
	}

	if (latest_task)
		get_task_struct(latest_task);
	rcu_read_unlock();

	if (!latest_task)
		goto reschedule;

	/* Safely acquire a reference to mm; skip if the process exited */
	mm = get_task_mm(latest_task);
	if (!mm) {
		put_task_struct(latest_task);
		goto reschedule;
	}

	memset(&tmp, 0, sizeof(tmp));
	tmp.pid = latest_task->pid;
	get_task_comm(tmp.comm, latest_task);
	tmp.start_time_sec = div_u64(latest_task->start_boottime, NSEC_PER_SEC);
	tmp.collection_uptime_sec = ktime_get_boottime_seconds();
	tmp.pgd_base = (unsigned long)mm->pgd;

	mmap_read_lock(mm);
	/* Read Code, Data, Heap, Stack bounds and walk page tables here */
	mmap_read_unlock(mm);

	mmput(mm);
	put_task_struct(latest_task);

	mutex_lock(&data_lock);
	info.total_samples++;
	tmp.sample_num = info.total_samples;
	push_track(&tmp);
	mutex_unlock(&data_lock);

reschedule:
	schedule_delayed_work(&my_work, HZ * SECONDS_TO_ELAPSE);
}

static int hello_seq_show(struct seq_file *s, void *v)
{
	int i;

	seq_printf(s, "[2026-2 System Programming Assignment #2]\n");
	seq_printf(s, "ID: %s\n", STUDENT_ID);
	seq_printf(s, "Name: %s\n", STUDENT_NAME);
	seq_printf(s, "Current uptime (s): %llu\n", ktime_get_boottime_seconds());
	seq_printf(s, "Page size: %lu\n", PAGE_SIZE);

	mutex_lock(&data_lock);
	for (i = 0; i < info.count; i++) {
		struct trace_data *t = &info.tracks[i];
		seq_printf(s, "\n[Trace #%d]\n", i);
		seq_printf(s, "Sample: %d\n", t->sample_num);
		seq_printf(s, "Collection uptime (s): %llu\n", t->collection_uptime_sec);
		seq_printf(s, "Command: %s\n", t->comm);
		seq_printf(s, "PID: %d\n", t->pid);
		seq_printf(s, "Start time (s): %llu\n", t->start_time_sec);
		seq_printf(s, "PGD base: 0x%lx\n", t->pgd_base);
		/* Print Code, Data, Heap, Stack and VA -> PA translations here */
	}
	mutex_unlock(&data_lock);

	return 0;
}

static struct seq_operations hello_seq_ops = {
	.start = hello_seq_start,
	.next = hello_seq_next,
	.stop = hello_seq_stop,
	.show = hello_seq_show
};

static int hello_proc_open(struct inode *inode, struct file *file)
{
	return seq_open(file, &hello_seq_ops);
}

static const struct proc_ops hello_proc_ops = {
	.proc_open = hello_proc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = seq_release
};

static int __init hello_init(void)
{
	if (!proc_create(PROC_NAME, 0400, NULL, &hello_proc_ops))
		return -ENOMEM;

	/* Schedule the first collection ~10 seconds after module load */
	schedule_delayed_work(&my_work, HZ * SECONDS_TO_ELAPSE);
	return 0;
}

static void __exit hello_exit(void)
{
	/* Stop rescheduling and wait for any running worker before cleanup */
	cancel_delayed_work_sync(&my_work);
	remove_proc_entry(PROC_NAME, NULL);
}

module_init(hello_init);
module_exit(hello_exit);
