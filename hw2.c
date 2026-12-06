#include <linux/module.h>
#include <linux/proc_fs.h>

#include <linux/workqueue.h>  // required for workqueues

#include <linux/sched/signal.h>   // for_each_process_thread
#include <linux/jiffies.h> // for HZ macro 


#define PROC_NAME "hw2"
#define STUDENT_ID "2026848368"
#define STUDENT_NAME "Simone Rea"
#define LINE_LENGHT 40
#define SECONDS_TO_ELAPSE 10

MODULE_AUTHOR("Simone, Rea");
MODULE_LICENSE("GPL");

static DEFINE_MUTEX(data_lock);
struct _info{
	char msg[64];
} info;



static void routine(struct work_struct *work);
static DECLARE_DELAYED_WORK(my_work, routine);


static void print_line(struct seq_file *s){
    int i = 0;
    while(i++ < LINE_LENGHT)
	seq_printf(s,"-");
    seq_printf(s,"\n");
}

static void *hello_seq_start(struct seq_file *s, loff_t *pos)
{
    static unsigned long counter = 0;
    if (*pos == 0)
        return &counter;
    else {
        *pos = 0;
        return NULL;
    }
}

static void *hello_seq_next(struct seq_file *s, void *v, loff_t *pos)
{
    unsigned long *tmp_v = (unsigned long *)v;
    (*tmp_v)++;
    (*pos)++;
    return NULL;
}


/* Same as count_fair but we only consider tasks on (int *cpu) */
static int count_fair_on_cpu(int cpu)
{
    struct task_struct *g, *p;
    unsigned int fair_total = 0;

    for_each_process_thread(g, p) {

        if (!is_fair(p)){
            continue;
	}

	/* We check by comparing CPU value in p */
	/* We also check that the task is actually in the tree with RB_EMPTY_NODE */
        if (p->on_rq && task_cpu(p) == cpu && p != current && !p->on_cpu)             
            fair_total++;
    }

    return fair_total;
}


static void routine(struct work_struct *work){


	mutex_lock(&data_lock);
	strscpy(info.msg, "Ciao", sizeof(info.msg));
    	mutex_unlock(&data_lock);

}


static int hello_seq_show(struct seq_file *s, void *v)
{
    int queued_fair_tasks_count;
    loff_t *spos = (loff_t *) v;
    seq_printf(s, "ID: %s\n", STUDENT_ID);
    seq_printf(s, "Name: %s\n", STUDENT_NAME);

    // Need to print Current uptime

    /* Use PAGE_SIZE macro from asm/page.h */
    seq_printf(s, "Page size: %d\n", PAGE_SIZE);


    /* schedule a workqueue that perform a routine() function every N seconds
     * The routine must: 
     * 		search for_each_thread the one with highest uptime, taking highest PID 
     * 		in ties cases
     *
     * 		lock on the process, get its:
     * 			PID
     * 			command name
     * 			start time (where 0 is booting time, in seconds)
     * 			collection uptime (same as above)
     * 			PGD bas
     *		then look at the following regions:
			▪ Code: [mm->start_code, mm->end_code).
			▪ Data: [mm->start_data, mm->end_data).
			▪ Heap: [mm->start_brk, mm->brk), the brk-managed heap.
			▪ Stack: [vma->vm_start, vma->vm_end
		and only for Code take first and last addr (which is edge - 1) and
		follow the transcription from virtual addr to physical addr through PGD, P4D, PUD, PMD and PTE in exadecimal
		If any of the following errors occurs print this:
			FOLDED (a node of the chain is folded)
			NOT_PRESENT (the chain breaks before finding a PA)
			HUGE (if there is something above PGD, report HUGE and do not go down to PTE)
			CHANGED (if change detected (?))
		For the other just do a VA -> PA transcription.
     * 			[Return N/A if they are empty]*/

    mutex_lock(&data_lock);
    seq_printf(s, "Msg: %s\n", info.msg);
    mutex_unlock(&data_lock);

    rcu_read_lock();
    rcu_read_unlock();

    return 0;
}

static struct seq_operations hello_seq_ops = {
    .start = hello_seq_start,
    .next = hello_seq_next,
    .stop = hello_seq_stop,
    .show = hello_seq_show
};

static int hello_proc_open(struct inode *inode, struct file *file) {
    return seq_open(file, &hello_seq_ops);
}

static const struct proc_ops hello_proc_ops = {
    .proc_open = hello_proc_open,
    .proc_read = seq_read,
    .proc_lseek = seq_lseek,
    .proc_release = seq_release
};

static int __init hello_init(void) {
    struct proc_dir_entry *proc_file_entry;
    proc_file_entry = proc_create(PROC_NAME, 0400, NULL, &hello_proc_ops);


    /* Define and inizialize workqueue */
    schedule_delayed_work(&my_work, HZ * SECONDS_TO_ELAPSE);

    mutex_lock(&data_lock);
    info.msg = "Bellezza";
    mutex_unlock(&data_lock);

    return 0; 
}

static void __exit hello_exit(void) {
    cancel_delayed_work_sync(&my_work);
    remove_proc_entry(PROC_NAME, NULL);
}

module_init(hello_init);
module_exit(hello_exit);
