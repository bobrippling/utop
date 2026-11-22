#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <pwd.h>
#include <grp.h>

#include "structs.h"
#include "proc.h"
#include "util.h"
#include "main.h"
#include "machine.h"

#define PROC_IS_KERNEL(p) ((p)->ppid == 0 || (p)->ppid == 2)

/* Processes are saved into a hash table with size HASH_TABLE_SIZE and
 * key pid % HASH_TABLE_SIZE. If the key already exists, the new
 * element is appended to the last one throught hash_next:

 [     0] = { NULL },
 [     1] = { { "vim", 4321 }, NULL },
 [     2] = { { "sh",  9821 }, { "xterm", 9801 }, NULL }
 ...
 [NPROCS] = { NULL },

*/

static void proc_add_child(struct myproc *parent, struct myproc *child)
{
	size_t n = 0;
	struct myproc **i;

	for(i = parent->children; i && *i; i++, n++);

	n++; /* new */

	parent->children = urealloc(parent->children, (n + 1) * sizeof *parent->children);
	parent->children[n - 1] = child;
	parent->children[n]     = NULL;
}

static void proc_rm_child(struct myproc *parent, struct myproc *p)
{
	size_t n, idx, found;
	struct myproc **pi;

	n = idx = found = 0;

	for(pi = parent->children; pi && *pi; pi++, n++)
		if(*pi == p)
			found = 1;
		else if(!found)
			idx++;

	if(!found)
		return;

	if(n <= 1){
		free(parent->children);
		parent->children = NULL;
	}else{
		n--; /* gone */

		/*memmove(parent->children + idx,
		parent->children + idx + 1,
		n * sizeof *parent->children);*/
		size_t i;
		for(i = idx; i < n; i++)
			parent->children[i] = parent->children[i + 1];

		parent->children = urealloc(parent->children, (n + 1) * sizeof *parent->children);
		parent->children[n] = NULL;
	}
}

void proc_clear_namespaces(struct myproc *p)
{
	size_t i;

	for(i = 0; i < p->n_namespaces; i++)
		free(p->namespaces[i].name);
	free(p->namespaces);

	p->namespaces = NULL;
	p->n_namespaces = 0;
}

static void proc_free(struct myproc *p, struct processes *procs)
{
	struct myproc *i = proc_get(procs, p->ppid);

	/* remove parent references */
	if(i)
		proc_rm_child(i, p);

	/* remove hash-table references */

	i = procs->table[p->pid % HASH_TABLE_SIZE];
	if(i == p){
		procs->table[p->pid % HASH_TABLE_SIZE] = p->hash_next;
	}else{
		while(i && i->hash_next != p)
			i = i->hash_next;
		if(i)
			/* i->hash_next is p, reroute */
			i->hash_next = p->hash_next;
	}

	free(p->unam);
	free(p->gnam);

	free(p->shell_cmd);
	/*free(p->argv0_basename); - do not free*/
	argv_free(p->argc, p->argv);

	free(p->tty);
	free(p->children);

	proc_clear_namespaces(p);

	free(p);
}

void proc_set_visible_filter(struct processes *procs, proc_visible_fn *fn)
{
	procs->visible_filter = fn;
}

int proc_is_visible(struct processes *procs, struct myproc *p)
{
	return !procs->visible_filter || procs->visible_filter(p);
}

struct myproc *proc_get(struct processes *procs, pid_t pid)
{
	struct myproc *p;

	if(pid >= 0)
		for(p = procs->table[pid % HASH_TABLE_SIZE]; p; p = p->hash_next)
			if(p->pid == pid)
				return p;

	return NULL;
}

// Add a struct myproc pointer to the hash table
void proc_addto(struct processes *procs, struct myproc *p)
{
	struct myproc *last = procs->table[p->pid % HASH_TABLE_SIZE];

	if(last){
		while(last->hash_next)
			last = last->hash_next;
		last->hash_next = p;
	}else{
		procs->table[p->pid % HASH_TABLE_SIZE] = p;
	}
	p->hash_next = NULL;

	struct myproc *parent = proc_get(procs, p->ppid);
	if(parent)
		proc_add_child(parent, p);
}

// initialize the process table
struct processes *proc_init(void)
{
	return umalloc(sizeof(struct processes));
}

const char *proc_state_str(struct myproc *p)
{
	return (const char *[]){
		"R",
			"S",
			"D",
			"T",
			"Z",
			"X",
			"t",
			"?",
	}[p->state];
}

void proc_create_shell_cmd(struct myproc *this)
{
	char *cmd;
	size_t cmd_len;

	/* recreate this->shell_cmd from argv */
	for(size_t i = cmd_len = 0; i < this->argc; i++)
		cmd_len += strlen(this->argv[i]) + 1;

	free(this->shell_cmd);
	this->shell_cmd = umalloc(cmd_len + 1);

	cmd = this->shell_cmd;
	for(size_t i = 0; i < this->argc; i++)
		cmd += sprintf(cmd, "%s ", this->argv[i]);
}

static void reparent(struct myproc *p, struct processes *procs, pid_t oldppid)
{
	struct myproc *old_parent = proc_get(procs, oldppid);
	if(old_parent)
		proc_rm_child(old_parent, p);

	struct myproc *parent = proc_get(procs, p->ppid);

	if(parent){
		proc_add_child(parent, p);
	}else{
		/* TODO: reparent to init? */
	}
}

static void proc_update_single(
		struct myproc *proc,
		struct processes *procs,
		struct sysinfo *info)
{
	if(machine_proc_exists(proc)){
		const pid_t oldppid = proc->ppid;

		machine_update_proc(proc, info);

		info->count++;

		if(PROC_IS_KERNEL(proc))
			info->count_kernel++;

		if(proc->uid == globals.uid)
			info->owned++;
		info->procs_in_state[proc->state]++;

		if(oldppid != proc->ppid)
			reparent(proc, procs, oldppid);

		proc_create_shell_cmd(proc);
	}else{
		proc_free(proc, procs);
	}
}

enum proc_state proc_state_parse(char c)
{
	switch(c){
		case 'R': return PROC_STATE_RUN;
		case 'I': /* very sleepy - "idle" */
		case 'S': return PROC_STATE_SLEEP;
		case 'U': /* uninterruptible wait */
		case 'D': return PROC_STATE_DISK;
		case 'T': return PROC_STATE_STOPPED;
		case 'Z': return PROC_STATE_ZOMBIE;
		case 'X': return PROC_STATE_DEAD;
		case 't': return PROC_STATE_TRACE;

		default:
							return PROC_STATE_OTHER;
	}
}

const char *proc_str(struct myproc *p)
{
	static char buf[256];

	snprintf(buf, sizeof buf,
			"{ pid=%d, ppid=%d, state=%d, cmd=\"%s\"}",
			p->pid, p->ppid, (int)p->state, p->shell_cmd);

	return buf;
}

void proc_update(struct processes *procs, struct sysinfo *info)
{
	int i;

	info->count = info->count_kernel = info->owned = 0;
	memset(info->procs_in_state, 0, sizeof info->procs_in_state);

	for(i = 0; i < HASH_TABLE_SIZE; i++){
		struct myproc **change_me;
		struct myproc *p;

		change_me = &procs->table[i];

		for(p = procs->table[i]; p; ){
			if(p){
				if(!machine_proc_exists(p)){
					/* dead */
					struct myproc *next = p->hash_next;
					*change_me = next;
					proc_free(p, procs);
					p = next;
				}else{
					proc_update_single(p, procs, info);

					change_me = &p->hash_next;
					p = p->hash_next;
				}
			}
		}
	}

	machine_proc_get_more(procs);
}

void proc_dump(struct processes *ps, FILE *f)
{
	struct myproc *p;
	int i;

	ITER_PROCS(i, p, ps)
		fprintf(f, "%s\n", proc_str(p));
}

struct myproc *proc_find(const char *str, struct processes *ps)
{
	return proc_find_n(str, ps, 0);
}

static int proc_find_match(const char *shell_cmd, const char *search_str)
{
	/* TODO: regex */
	return !!ustrcasestr(shell_cmd, search_str);
}

static struct myproc *proc_find_n_child(const char *str, struct myproc *proc, int *n)
{
	struct myproc **i;

	if(proc->shell_cmd && proc_find_match(proc->shell_cmd, str) && --*n < 0)
		return proc;

	for(i = proc->children; i && *i; i++){
		struct myproc *p = *i;

		if((p = proc_find_n_child(str, p, n)))
			return p;
	}

	return NULL;
}

struct myproc *proc_find_n(const char *str, struct processes *ps, int n)
{
#ifdef HASH_TABLE_ORDER
	struct myproc *p;
	int i;

	if(str)
		ITER_PROCS(i, p, ps)
			if(p->shell_cmd && proc_find_match(p->shell_cmd, str) && n-- <= 0)
				return p;

	return NULL;
#else
	/* search in the same order the procs are displayed */
	// TODO: multiple parents
	return proc_find_n_child(str, proc_first(ps), &n);
#endif
}

static int proc_to_idx_nested(
		struct processes *procs,
		struct myproc *head, struct myproc *const searchee,
		int *py, int in_fold)
{
	if(head == searchee)
		return 1;

	if(!in_fold && proc_is_visible(procs, head))
		++*py;

	for(struct myproc **iter = head->children;
			iter && *iter;
			iter++)
	{
		if(searchee == *iter)
			return 1;

		if(proc_to_idx_nested(procs, *iter, searchee, py, in_fold || head->folded))
			return 1;
	}

	return 0;
}

int proc_to_idx(struct processes *procs, struct myproc *searchee, int *py)
{
	ITER_PROC_HEADS(struct myproc *, head, procs)
		if(proc_to_idx_nested(procs, head, searchee, py, head->folded))
			return 1;

	return 0;
}

static struct myproc *proc_from_idx_nested(struct processes *procs, struct myproc *head, int *idx)
{
	if(proc_is_visible(procs, head)){
		if(*idx == 0)
			return head;
		--*idx;
	}

	for(struct myproc **iter = head->children;
			iter && *iter;
			iter++)
	{
		if(!(*iter)->folded){
			struct myproc *sub = proc_from_idx_nested(procs, *iter, idx);
			if(sub)
				return sub;
		}else if(proc_is_visible(procs, *iter)){
			if(*idx == 0)
				return *iter;
			--*idx;
		}
	}

	return NULL;
}

struct myproc *proc_from_idx(struct processes *procs, int *idx)
{
	// TODO: kernel threads

	if(*idx < 0)
		return NULL;

	ITER_PROC_HEADS(struct myproc *, head, procs){
		struct myproc *test = proc_from_idx_nested(procs, head, idx);

		if(test)
			return test;
	}

	return NULL;

#undef RET
}

struct myproc *proc_first(struct processes *procs)
{
	struct myproc *p = proc_get(procs, 1); /* init */
	int i;

	if(p)
		return p;

	/* the most parent-y */
	ITER_PROCS(i, p, procs)
		if(p->ppid == 0)
			return p;

	ITER_PROCS(i, p, procs)
		if(p->ppid == 1)
			return p;

	ITER_PROCS(i, p, procs)
		if(!proc_get(procs, p->ppid))
			return p;

	return NULL;
}

struct myproc *proc_first_next(struct processes *procs)
{
	struct myproc *p;
	int i;

	ITER_PROCS(i, p, procs)
		if(!p->mark && !proc_get(procs, p->ppid))
			return p;

	ITER_PROCS(i, p, procs)
		if(!p->mark)
			return p;

	return NULL;
}

void proc_link_orphans(struct processes *procs)
{
	int i;
	struct myproc *p;

	ITER_PROCS(i, p, procs) {
		struct myproc *parent = proc_get(procs, p->ppid);
		if(!parent) continue;

		int found = 0;
		for(struct myproc **ci = parent->children; ci && *ci; ci++){
			if(*ci == p){
				found = 1;
				break;
			}
		}

		if(!found)
			proc_add_child(parent, p);
	}
}

void proc_unmark(struct processes *procs)
{
	struct myproc *p;
	int i;

	ITER_PROCS(i, p, procs)
		/* unmark everything except those whose ppids we don't have yet */
		p->mark = p->ppid == -1;
}

void proc_mark_kernel(struct processes *procs)
{
	struct myproc *p;
	int i;

	ITER_PROCS(i, p, procs)
		if(PROC_IS_KERNEL(p))
			p->mark = 1;
}
