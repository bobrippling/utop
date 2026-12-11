#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "namespace.h"
#include "structs.h"
#include "util.h"
#include "proc.h"

static struct ns_info *ns_filter_list = NULL;
static size_t ns_filter_n = 0;

static int ns_filter_cmp(const void *va, const void *vb)
{
	const struct ns_info *a = va, *b = vb;

	return strcmp(a->name, b->name);
}

static int proc_has_ns(struct myproc *p, const char *name, ino_t inode)
{
	size_t i;

	for(i = 0; i < p->n_namespaces; i++)
		if(p->namespaces[i].inode == inode && !strcmp(p->namespaces[i].name, name))
			return 1;

	return 0;
}

void ns_filter_clear(void)
{
	size_t i;

	for(i = 0; i < ns_filter_n; i++)
		free(ns_filter_list[i].name);
	free(ns_filter_list);

	ns_filter_list = NULL;
	ns_filter_n = 0;
}

int ns_filter_active(void)
{
	return ns_filter_n > 0;
}

int ns_filter_matches(struct myproc *p)
{
	size_t i = 0;

	/* relies on sorted-by-type */
	while(i < ns_filter_n){
		const char *name = ns_filter_list[i].name;
		int matched = 0;

		for(; i < ns_filter_n && !strcmp(ns_filter_list[i].name, name); i++)
			if(!matched && proc_has_ns(p, ns_filter_list[i].name, ns_filter_list[i].inode))
				matched = 1;

		if(!matched)
			return 0;
	}

	return 1;
}

void ns_filter_set(const struct ns_info *picks, size_t n)
{
	size_t i;

	ns_filter_clear();

	if(!n)
		return;

	ns_filter_list = umalloc(n * sizeof *ns_filter_list);
	ns_filter_n = n;

	for(i = 0; i < n; i++){
		ns_filter_list[i].name = ustrdup(picks[i].name);
		ns_filter_list[i].inode = picks[i].inode;
	}

	qsort(ns_filter_list, ns_filter_n, sizeof *ns_filter_list, ns_filter_cmp);
}

static int ns_filter_contains(const char *name, ino_t inode)
{
	size_t i;

	for(i = 0; i < ns_filter_n; i++)
		if(ns_filter_list[i].inode == inode && !strcmp(ns_filter_list[i].name, name))
			return 1;

	return 0;
}

static int ns_pick_cmp(const void *va, const void *vb)
{
	const struct ns_entry *a = va, *b = vb;
	int c;

	if(a->mine != b->mine)
		return b->mine - a->mine;

	c = strcmp(a->name, b->name);
	if(c)
		return c;

	if(a->inode < b->inode)
		return -1;
	if(a->inode > b->inode)
		return 1;

	return 0;
}

struct ns_entry *ns_collect_entries(struct processes *procs, struct myproc *ref, size_t *out_n)
{
	struct ns_entry *list = NULL;
	size_t list_n = 0;
	int i_proc;
	struct myproc *p;
	size_t i_list;

	ITER_PROCS(i_proc, p, procs){
		size_t i_ns;

		for(i_ns = 0; i_ns < p->n_namespaces; i_ns++){
			struct ns_info *ns = &p->namespaces[i_ns];
			struct ns_entry *ent;

			for(i_list = 0; i_list < list_n; i_list++){
				ent = &list[i_list];

				if(ent->inode == ns->inode && !strcmp(ent->name, ns->name))
					break;
			}

			if(i_list == list_n){
				list = urealloc(list, (list_n + 1) * sizeof *list);
				ent = &list[list_n];

				memset(ent, 0, sizeof *ent);
				snprintf(ent->name, sizeof ent->name, "%s", ns->name);
				ent->inode = ns->inode;
				list_n++;
			}

			ent->nprocs++;
		}
	}

	for(i_list = 0; i_list < list_n; i_list++){
		struct ns_entry *ent = &list[i_list];

		ent->mine = ref && proc_has_ns(ref, ent->name, ent->inode);
		ent->selected = ns_filter_contains(ent->name, ent->inode);
	}

	qsort(list, list_n, sizeof *list, ns_pick_cmp);

	*out_n = list_n;
	return list;
}
