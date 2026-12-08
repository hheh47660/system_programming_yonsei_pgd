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
#define NUMBER_OF_TRACES 5

MODULE_AUTHOR("Simone, Rea");
MODULE_LICENSE("GPL");

typedef enum {
	CHANGED,
	NOT_PRESENT,
	HUGE,
	SUCCESS
} page_table_walk_status;

struct addr {
	unsigned long va; /* virtual address */
	unsigned long pa; /* physical address */
	page_table_walk_status status;
	const char *huge_level;
};

struct addr_range {
	struct addr start;
	struct addr end;
	bool valid;
};

struct page_table_addr {
	unsigned long va; /* virtual address */
	unsigned long val;
	bool folded; /* true if the page table entry is folded */
	bool huge; /* true if the page table entry is a leaf when should not be */
	bool visited;
};

struct page_table_walk {
	unsigned long va; /* virtual address */
	unsigned long pa;
	struct page_table_addr pgd;
	struct page_table_addr p4d;
	struct page_table_addr pud;
	struct page_table_addr pmd;
	struct page_table_addr pte;

	page_table_walk_status status;
	const char *huge_level;
};

struct trace_data {
	int sample_num;
	pid_t pid;
	char comm[TASK_COMM_LEN]; // Command name
	u64 start_time_sec;
	u64 collection_uptime_sec;
	unsigned long pgd_base;

	/* Add Code, Data, Heap, Stack bounds and page table walk fields here */
	struct addr_range code_range;
	struct addr_range data_range;
	struct addr_range heap_range;
	struct addr_range stack_range;

	/* Page table walk information */
	struct page_table_walk page_table_walk_info[2]; // First if start of code segment, second if end of code segment
};

struct _info {
	struct trace_data traces[NUMBER_OF_TRACES];
	int count;         /* Number of currently stored traces (0..5) */
	int total_samples; /* Monotonic sample counter */
} info;

static DEFINE_MUTEX(data_lock);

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
static void push_trace(struct trace_data *new_trace)
{
	if (info.count < NUMBER_OF_TRACES) {
		info.traces[info.count] = *new_trace;
		info.count++;
	} else {
		memmove(&info.traces[0], &info.traces[1],
			(NUMBER_OF_TRACES - 1) * sizeof(struct trace_data));
		info.traces[NUMBER_OF_TRACES - 1] = *new_trace;
	}
}

/* Wake the page tables storing each virtual and physical address */
static void page_table_walk(struct mm_struct *mm, unsigned long va, struct page_table_walk *walk)
{
	pgd_t *pgd;
	p4d_t *p4d;
	pud_t *pud;
	pmd_t *pmd, pmdval;
	pte_t *pte, entry;
	unsigned long pfn;

	/* Initialize struct page_table_walk */
	memset(walk, 0, sizeof(*walk));
	walk->va = va;
	walk->status = NOT_PRESENT;

	/* Page Global Directory */
	pgd = pgd_offset(mm, va);
	walk->pgd.visited = true;
	walk->pgd.va = (unsigned long)pgd;
	walk->pgd.val = pgd_val(*pgd);
	walk->pgd.folded = false;
	walk->pgd.huge = false;
	if (pgd_none(*pgd) || pgd_bad(*pgd) || !pgd_present(*pgd))
		return;

	/* Page 4 Directory */
	p4d = p4d_offset(pgd, va);
	walk->p4d.visited = true;
	walk->p4d.va = (unsigned long)p4d;
	walk->p4d.val = p4d_val(*p4d);
	walk->p4d.folded = mm_p4d_folded(mm); 
	walk->p4d.huge = false;
	if (!walk->p4d.folded) {
		if (p4d_none(*p4d) || p4d_bad(*p4d) || !p4d_present(*p4d))
			return;
	}

	/* Page Upper Directory */
	pud = pud_offset(p4d, va);
	walk->pud.visited = true;
	walk->pud.va = (unsigned long)pud;
	walk->pud.val = pud_val(*pud);
	walk->pud.folded = mm_pud_folded(mm);
	if (!walk->pud.folded) {
		if (pud_none(*pud) || !pud_present(*pud))
			return;
		if (pud_leaf(*pud)) {
			walk->pud.huge = true;
			walk->status = HUGE;
			walk->huge_level = "PUD";
			return;
		}
		if (pud_bad(*pud))
			return;
	}

	/* Page Middle Directory */
	pmd = pmd_offset(pud, va);
	walk->pmd.visited = true;
	walk->pmd.va = (unsigned long)pmd;
	walk->pmd.val = pmd_val(*pmd);
	walk->pmd.folded = mm_pmd_folded(mm);
	if (!walk->pmd.folded) {
		if (pmd_none(*pmd) || !pmd_present(*pmd))
			return;
		if (pmd_leaf(*pmd)) {
			walk->pmd.huge = true;
			walk->status = HUGE;
			walk->huge_level = "PMD";
			return;
		}
		if (pmd_bad(*pmd))
			return;
	}

	/* Page Table Entry */
	pmdval = READ_ONCE(*pmd);           
	pte = pte_offset_kernel(pmd, va);
	entry = ptep_get(pte);             
	walk->pte.va = (unsigned long)pte;

	if (!pmd_same(pmdval, READ_ONCE(*pmd))) {
		walk->status = CHANGED;
		return;
	}

	walk->pte.visited = true;
	walk->pte.val = pte_val(entry);
	walk->pte.folded = false;
	walk->pte.huge = false;

	if (!pte_present(entry)) {
		return;
	}

	/* Page Frame Number */ 
	pfn = pte_pfn(entry);
	walk->pa = (pfn << PAGE_SHIFT) | (va & ~PAGE_MASK);
	walk->status = SUCCESS;

}

/* Translate virtual address to physical address, 0 is used as error value */
static void physical_address_translation(struct mm_struct *mm, unsigned long va, struct addr *result)
{
	struct page_table_walk walk;
	page_table_walk(mm, va, &walk);

	result->va = va;
	result->status = walk.status;
	result->huge_level = walk.huge_level;
	if (walk.status == SUCCESS) {
		result->pa = walk.pa;
	} else {
		result->pa = 0;
	}
}

/* Populate struct addr_range */ 
static void populate_range(struct mm_struct *mm, unsigned long lo, unsigned long hi, struct addr_range *range)
{
	if (lo == 0 || hi <= lo) {
		range->valid = false;
		return;
	}

	range->valid = true;
	range->start.va = lo;
	range->end.va = hi;

	physical_address_translation(mm, lo, &range->start);
	physical_address_translation(mm, hi - 1, &range->end);
}

/* Populate segment information */
static void populate_segments_info(struct mm_struct *mm, struct trace_data *destination)
{
	struct vm_area_struct *vma;

	populate_range(mm, mm->start_code, mm->end_code, &destination->code_range);
	populate_range(mm, mm->start_data, mm->end_data, &destination->data_range);
	populate_range(mm, mm->start_brk, mm->brk, &destination->heap_range);

	vma = find_vma(mm, mm->start_stack);
	if (vma && vma->vm_start <= mm->start_stack && mm->start_stack < vma->vm_end) {
		populate_range(mm, vma->vm_start, vma->vm_end, &destination->stack_range);
	} else {
		destination->stack_range.valid = false;
	}
}

/* Populate code's page table walks in struct trace_data */ 
static void populate_code_page_table_walks(struct mm_struct *mm, struct trace_data *destination)
{
	if (!destination->code_range.valid)
		return;

	page_table_walk(mm, destination->code_range.start.va, &destination->page_table_walk_info[0]);
	page_table_walk(mm, destination->code_range.end.va, &destination->page_table_walk_info[1]);
}

/* Populate trace with given mm_struct for all segments */
static void populate_trace(struct task_struct *task, struct mm_struct *mm, struct trace_data *destination)
{
	memset(destination, 0, sizeof(*destination));

	destination->pid = task->pid;
	get_task_comm(destination->comm, task);
	destination->start_time_sec = div_u64(task->start_boottime, NSEC_PER_SEC);
	destination->collection_uptime_sec = ktime_get_boottime_seconds();
	destination->pgd_base = (unsigned long)mm->pgd;

	mmap_read_lock(mm);
	/* Read Code, Data, Heap, Stack bounds and walk page tables here */
	populate_segments_info(mm, destination);
	populate_code_page_table_walks(mm, destination);
	mmap_read_unlock(mm);

	mmput(mm);
	put_task_struct(task);
}

/* Routine ran by workqueue */
static void routine(struct work_struct *work)
{
	struct task_struct *p, *latest_task = NULL;
	struct mm_struct *mm;
	struct trace_data tmp;

	/* We look at each process, exclued Kernel Threads and pick most recent one */
	rcu_read_lock();
	for_each_process(p) {
		/* Exclude kernel threads and tasks without a user address space */
		if ((p->flags & PF_KTHREAD) || !p->mm)
			continue;

		/* Compare threads by start time (start_boottime), breaking ties by larger PID */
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

	/* Safely acquire a reference to mm and skip if the process exited */
	mm = get_task_mm(latest_task);
	if (!mm) {
		put_task_struct(latest_task);
		goto reschedule;
	}

	populate_trace(latest_task, mm, &tmp);

	mutex_lock(&data_lock);
	info.total_samples++;
	tmp.sample_num = info.total_samples;
	push_trace(&tmp);
	mutex_unlock(&data_lock);

reschedule:
	schedule_delayed_work(&my_work, HZ * SECONDS_TO_ELAPSE);
}

/* Print the physical address or error message in case of translation error */
static void print_physical_addr_or_error(struct seq_file *s, struct addr addr)
{
	if (addr.status == SUCCESS) {
		seq_printf(s, "0x%lx", addr.pa);
	} else if (addr.status == HUGE) {
		if (addr.huge_level)
			seq_printf(s, "HUGE (%s)", addr.huge_level);
		else
			seq_printf(s, "HUGE");
	} else if (addr.status == CHANGED) {
		seq_printf(s, "CHANGED");
	} else {
		seq_printf(s, "NOT_PRESENT");
	}
}

/* Print the page table address or error message */
static void print_page_table_addr(struct seq_file *s, const char *level, struct page_table_addr addr)
{
	if (!addr.visited)
		return;

	if (addr.folded) {
		seq_printf(s, "\n\t%s: FOLDED", level);
	} else {
		seq_printf(s, "\n\t%s: 0x%lx, 0x%lx", level, addr.va, addr.val);
	}
}

/* Print the page table walk */
static void print_page_table_walk(struct seq_file *s, struct page_table_walk walk)
{
	print_page_table_addr(s, "PGD", walk.pgd);
	print_page_table_addr(s, "P4D", walk.p4d);
	print_page_table_addr(s, "PUD", walk.pud);
	print_page_table_addr(s, "PMD", walk.pmd);
	print_page_table_addr(s, "PTE", walk.pte);
}

/* Used to print standard region informations (Heap, Stack, Data) */
static void print_simple_region(struct seq_file *s, const char *name, struct addr_range range)
{
	if (!range.valid) {
		seq_printf(s, "\n%s: N/A", name);
		return;
	}

	seq_printf(s, "\n%s [0x%lx, 0x%lx)", name, range.start.va, range.end.va + 1);
	seq_printf(s, "\n\tfirst VA: 0x%lx\tfirst PA: ", range.start.va);
	print_physical_addr_or_error(s, range.start);
	seq_printf(s, "\n\tlast VA: 0x%lx\t\tlast PA: ", range.end.va);
	print_physical_addr_or_error(s, range.end);
}

/* Print general information and traces */
static int hello_seq_show(struct seq_file *s, void *v)
{
	int i;

	seq_printf(s, "[2026-2 System Programming Assignment #2]\n");
	seq_printf(s, "ID: %s\n", STUDENT_ID);
	seq_printf(s, "Name: %s\n", STUDENT_NAME);
	seq_printf(s, "Current uptime (s): %llu\n", ktime_get_boottime_seconds());
	seq_printf(s, "Page size: %lu\n", PAGE_SIZE);

	mutex_lock(&data_lock);
	/* For each process in the global array we print informations */ 
	for (i = 0; i < info.count; i++) {
		struct trace_data *t = &info.traces[i];
		seq_printf(s, "\n[Trace #%d]\n", i);
		seq_printf(s, "Sample: %d\n", t->sample_num);
		seq_printf(s, "Collection uptime (s): %llu\n", t->collection_uptime_sec);
		seq_printf(s, "Command: %s\n", t->comm);
		seq_printf(s, "PID: %d\n", t->pid);
		seq_printf(s, "Start time (s): %llu\n", t->start_time_sec);
		seq_printf(s, "PGD base: 0x%lx", t->pgd_base);

		/* Print segments Information and Code traces */
		if (!t->code_range.valid) {
			seq_printf(s, "\nCode: N/A");
		} else {
			seq_printf(s, "\nCode [0x%lx, 0x%lx)", t->code_range.start.va, t->code_range.end.va + 1);
			seq_printf(s, "\n\tfirst VA: 0x%lx", t->code_range.start.va);
			print_page_table_walk(s, t->page_table_walk_info[0]);
			seq_printf(s, "\n\tfirst PA: ");
			print_physical_addr_or_error(s, t->code_range.start);

			seq_printf(s, "\n\tlast VA: 0x%lx", t->code_range.end.va);
			print_page_table_walk(s, t->page_table_walk_info[1]);
			seq_printf(s, "\n\tlast PA: ");
			print_physical_addr_or_error(s, t->code_range.end);
		}

		print_simple_region(s, "Data", t->data_range);
		print_simple_region(s, "Heap", t->heap_range);
		print_simple_region(s, "Stack", t->stack_range);
		seq_printf(s, "\n");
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
