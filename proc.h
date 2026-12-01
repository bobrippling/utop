#ifndef PROC_H
#define PROC_H

struct sysinfo;

#define HASH_TABLE_SIZE 128

/* Optional display/visibility filter. NULL (the default) means every
 * process is visible. */
typedef int proc_visible_fn(struct myproc *);

/* The hash table of every known process, plus whatever's associated
 * with the process list as a whole (currently just the visibility
 * filter) rather than any one process. */
struct processes
{
	struct myproc *table[HASH_TABLE_SIZE];
	proc_visible_fn *visible_filter;
};

struct processes *proc_init(void);
struct myproc  *proc_get(struct processes *, pid_t);
void          proc_update(struct processes *procs, struct sysinfo *info);
void          proc_cleanup(struct processes *);
void          proc_addto(struct processes *procs, struct myproc *p);
void          proc_create_shell_cmd(struct myproc *this);

struct myproc  *proc_to_list(struct processes *);
struct myproc  *proc_to_tree(struct processes *);
struct myproc  *proc_find(  const char *, struct processes *);
struct myproc  *proc_find_n(const char *, struct processes *, int);
const char     *proc_str(struct myproc *p);
const char     *proc_state_str(struct myproc *p);
int            proc_listcontains(struct processes *procs, pid_t pid);
int            proc_to_idx(struct processes *procs, struct myproc *searchee, int *py);
struct myproc  *proc_from_idx(struct processes *procs, int *idx);

struct myproc  *proc_first(     struct processes *procs);
struct myproc  *proc_first_next(struct processes *procs);
void            proc_unmark(struct processes *procs);
void            proc_link_orphans(struct processes *procs);
void            proc_mark_kernel(struct processes *procs);

void proc_dump(struct processes *ps, FILE *f);

enum proc_state proc_state_parse(char c);

#define ITER_PROC_HEADS(ty, p, procs)  \
	for(ty p = proc_first(procs);        \
			p;                               \
			p = proc_first_next(procs))

void proc_set_visible_filter(struct processes *procs, proc_visible_fn *fn);
int  proc_is_visible(struct processes *procs, struct myproc *p);

#endif
