#ifndef NAMESPACE_H
#define NAMESPACE_H

#include <sys/types.h>

struct ns_info
{
	char *name; /* "net", "pid", "mnt", "uts", etc - allocated */
	ino_t inode;
};

struct ns_entry
{
	char name[32];
	ino_t inode;
	int nprocs;
	int mine; /* belongs to the reference ("current") process */
	int selected;
};

struct myproc;
struct processes;

void ns_filter_clear(void);
int ns_filter_active(void);
int ns_filter_matches(struct myproc *p);
void ns_filter_set(const struct ns_info *, size_t);

struct ns_entry *ns_collect_entries(struct processes *procs, struct myproc *ref, size_t *out_n);

#endif
