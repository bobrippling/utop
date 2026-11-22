#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <paths.h>
#include <sys/types.h>
#include <sys/stat.h> // S_IFCHR
#include <sys/file.h> // O_RDONLY
#include <time.h>
#include <dirent.h>
#include <ctype.h>

#include "util.h"
#include "proc.h"
#include "machine.h"
#include "main.h"
#include "structs.h"

#define MACHINE_HAS_NAMESPACES 1

#define STAT_PATH(buf, pid) \
	snprintf(buf, sizeof buf, "/proc/%d/stat", pid);

/* needed for tty device id */
#ifndef minor
#  define minor(x) ((x) & 0xff)
#endif

/* these are for detailing the memory statistics */
static const char *memorynames[] = {
	"Active, ", "Inact, ", "Wired, ", "Cache, ", "Buf, ",
	"Free", NULL
};

void machine_init(struct sysinfo *info)
{
	// get uptime and calculate bootime from it
	FILE *f;
	char buf[64];
	time_t now;

	time(&now);

	if((f = fopen("/proc/uptime", "r"))){
		for(;;){
			unsigned long uptime_secs;
			if(!fgets(buf, sizeof buf - 1, f))
				break;

			if(sscanf(buf, "%lu", &uptime_secs))
				info->boottime.tv_sec = now - uptime_secs;

			break;
		}
		fclose(f);
	}

	machine_update(info);
}

void machine_term()
{
}

static void get_load_average(struct sysinfo *info)
{
#ifdef FLOAT_SUPPORT
	FILE *f;
	char buf[64];

	if((f = fopen("/proc/loadavg", "r"))){
		for(;;){
			double avg_1, avg_5, avg_15;

			if(!fgets(buf, sizeof buf -1, f))
				break;

			if(sscanf(buf, "%lf %lf %lf", &avg_1, &avg_5, &avg_15)){
				info->loadavg[0] = avg_1;
				info->loadavg[1] = avg_5;
				info->loadavg[2] = avg_15;
			}
			break;
		}
		fclose(f);
	}
#else
	(void)info;
#endif
}

static void get_mem_usage(struct sysinfo *info)
{
	FILE *f;
	char buf[256];
	long unsigned mem_val = 0;

	if((f = fopen("/proc/meminfo", "r"))){
		while (!feof(f)) {

			char *c, *key, *mem;

			if(!fgets(buf, sizeof buf -1, f))
				break;

			/* Format:
Key:     val kB
*/

			c = strchr(buf, ':'); // find ':' seperator

			if(!c)
				continue;

			key = buf; // pointer to the beginning of the line
			mem = c+1; // mem points to char after ':'
			*c = '\0'; // terminate key string

			while(isspace(*c++)); // Skip whitespaces
			mem = c+1; // Pointer to the beginning of the numerical value

			if (key && mem) {
				if (!strcmp("Active", key)) {
					if (sscanf(mem, "%lu", &mem_val))
						info->memory[0] = mem_val;
				}
				if (!strcmp("Inactive", key)) {
					if (sscanf(mem, "%lu", &mem_val))
						info->memory[1] = mem_val;
				}
				// TODO: Wired?
				info->memory[2] = 0;

				if (!strcmp("Cached", key)) {
					if (sscanf(mem, "%lu", &mem_val))
						info->memory[3] = mem_val;
				}
				if (!strcmp("Buffers", key)) {
					if (sscanf(mem, "%lu", &mem_val))
						info->memory[4] = mem_val;
				}
				if (!strcmp("MemFree", key)) {
					if (sscanf(mem, "%lu", &mem_val))
						info->memory[5] = mem_val;
				}
			}
		}
		fclose(f);
	}
}

static void get_cpu_stats(struct sysinfo *info)
{
	FILE *f;
	char buf[128];
	unsigned long total_busy, total_all, idle_delta;
	int i;

	for(i = 0; i < 8; i++)
		info->prev_cpu_ticks[i] = info->cpu_ticks[i];

	if((f = fopen("/proc/stat", "r"))){
		if(fgets(buf, sizeof buf - 1, f)){
			int n = sscanf(buf, "cpu %lu %lu %lu %lu %lu %lu %lu %lu",
				&info->cpu_ticks[0], &info->cpu_ticks[1], &info->cpu_ticks[2], &info->cpu_ticks[3],
				&info->cpu_ticks[4], &info->cpu_ticks[5], &info->cpu_ticks[6], &info->cpu_ticks[7]);

			/* old kernel without steal time */
			if(n == 7)
				info->cpu_ticks[7] = 0;
			else if(n == 8)
				; /* fine */
			else
				return; /* couldn't read stats */
		}
		fclose(f);
	}

	idle_delta = info->cpu_ticks[3] - info->prev_cpu_ticks[3];
	total_all = 0;

	for(i = 0; i < 8; i++){
		unsigned long delta = info->cpu_ticks[i] - info->prev_cpu_ticks[i];
		total_all += delta;
	}

	total_busy = total_all - idle_delta;

	if(total_all > 0){
#ifdef FLOAT_SUPPORT
		info->total_cpu_pct = total_busy * 100.0f / total_all;
#else
		info->total_cpu_pct = total_busy * 100 / total_all;
#endif
	}else{
		info->total_cpu_pct = 0;
	}
}

void machine_update(struct sysinfo *info)
{
	get_load_average(info);
	get_mem_usage(info);
	get_cpu_stats(info);
}

int machine_proc_exists(struct myproc *p)
{
	char buf[64];
	snprintf(buf, sizeof buf, "/proc/%d", p->pid);
	return access(buf, F_OK) == 0;
}

static void machine_read_argv(struct myproc *p)
{
	// cmdline
	char path[64];
	char *cmd = NULL;
	int len;

	snprintf(path, sizeof path, "/proc/%d/cmdline", p->pid);

	if(fline(path, &cmd, &len) && len){
		int i, nuls;
		char *last, *pos;

		for(i = nuls = 0; i < len; i++)
			if(cmd[i] == '\0')
				nuls++;

		if(len && nuls == 0){
			/* rewritten and there are no nuls */
			cmd = urealloc(cmd, ++len);
			cmd[len-1] = '\0';
			nuls++;
		}

		argv_free(p->argc, p->argv);

		p->argc = nuls;
		p->argv = umalloc((p->argc + 1) * sizeof *p->argv);

		for(i = nuls = 0, last = cmd; i < len; i++){
			// nuls is the argv index
			if(cmd[i] == '\0'){
				p->argv[nuls++] = ustrdup(last);
				last = cmd + i + 1;
			}
		}
		p->argv[p->argc] = NULL;

		if(p->argv[0]){
			if((pos = strchr(p->argv[0], ':'))){
				/* sshd: ... */
				p->argv0_basename = p->argv[0];
			}else{
				pos = strrchr(p->argv[0], '/'); /* locate the last '/' in argv[0], which is the full command path */

				/* malloc in just a second.. */
				if(!pos++)
					pos = p->argv[0];
				p->argv0_basename = pos;
			}
		}
	}else{
		free(cmd);
		cmd = NULL;

		/* no cmdline, get argv from $pid/stat */
		STAT_PATH(path, p->pid);

		if(fline(path, &cmd, NULL)){
			char *end, *start;

			start = strchr(cmd, '(');
			if(!start)
				goto fin;

			end = strchr(start + 1, ')');
			if(!end)
				goto fin;

			argv_free(p->argc, p->argv);

			p->argc = 1;
			p->argv = umalloc(2 * sizeof *p->argv);

			*end = '\0';
			p->argv[0] = ustrdup(start + 1);
		}
	}

fin:
	free(cmd);
}

void machine_read_namespaces(struct myproc *p)
{
	char dirpath[64];
	DIR *d;
	struct dirent *ent;

	proc_clear_namespaces(p);

	snprintf(dirpath, sizeof dirpath, "/proc/%d/ns", p->pid);

	d = opendir(dirpath);
	if(!d)
		return;

	while((ent = readdir(d))){
		char linkpath[96], target[160];
		char type[32];
		unsigned long inode;
		ssize_t len;

		if(ent->d_name[0] == '.')
			continue;

		snprintf(linkpath, sizeof linkpath, "%s/%s", dirpath, ent->d_name);

		len = readlink(linkpath, target, sizeof target - 1);
		if(len < 0)
			continue;
		target[len] = '\0';

		/* target is of the form "type:[inode]" */
		if(sscanf(target, "%31[^:]:[%lu]", type, &inode) != 2)
			continue;

		p->namespaces = urealloc(p->namespaces,
				(p->n_namespaces + 1) * sizeof *p->namespaces);
		p->namespaces[p->n_namespaces].name  = ustrdup(type);
		p->namespaces[p->n_namespaces].inode = (ino_t)inode;
		p->n_namespaces++;
	}

	closedir(d);
}

int machine_update_proc(struct myproc *proc, struct sysinfo *info)
{
	char *buf;
	char path[64];

	STAT_PATH(path, proc->pid);

	if(fline(path, &buf, NULL)){
		int i;
		char *start = strrchr(buf, ')') + 2;
		char *iter;
		int ttyn = -1;

		i = 0;
		for(iter = strtok(start, " \t"); iter; iter = strtok(NULL, " \t")){
			switch(i++){
				/* NOTE: index numbers are zero-based on the first entry after "(process name)" */
				case 0:
					{
						/* state: convert to PROC_STATE */
						char c;
						if(sscanf(iter, "%c", &c) == 1)
							proc->state = proc_state_parse(c);
						break;
					}

#define INT(n, fmt, x) case n: sscanf(iter, fmt, x); break
					INT(1,  "%d", &proc->ppid);
					INT(4,  "%d", &ttyn);
					INT(5,  "%u", &proc->pgrp);

					INT(11, "%lu", &proc->utime);
					INT(12, "%lu", &proc->stime);
					INT(13, "%lu", &proc->cutime);
					INT(14, "%lu", &proc->cstime);
#undef INT
			}
		}
		free(buf);

		if(ttyn != -1){
			char ttybuf[16];
			snprintf(ttybuf, sizeof ttybuf, "pts/%d", minor(ttyn));
			proc->tty = ustrdup(ttybuf);
		}

		machine_read_argv(proc);
		machine_read_namespaces(proc);

		{
			unsigned long proc_total_ticks = proc->utime + proc->stime;
			unsigned long delta_ticks = proc_total_ticks - proc->prev_total_ticks;
			unsigned long total_cpu_delta = 0;

			for(i = 0; i < 8; i++)
				total_cpu_delta += info->cpu_ticks[i] - info->prev_cpu_ticks[i];

			proc->prev_total_ticks = proc_total_ticks;

			if(total_cpu_delta > 0){
#ifdef FLOAT_SUPPORT
				proc->cpu_pct = (double)delta_ticks * 100.0 / total_cpu_delta;
#else
				proc->cpu_pct = delta_ticks * 100 / total_cpu_delta;
#endif
			}else{
				proc->cpu_pct = 0;
			}
		}

		return 0;
	}else{
		return -1;
	}
}

static struct myproc *machine_proc_new(pid_t pid)
{
	struct myproc *this = NULL;
	char cmdln[32];
	struct stat st;

	this = umalloc(sizeof *this);
	memset(this, 0, sizeof *this);

	snprintf(cmdln, sizeof cmdln, "/proc/%d/task/%d/", pid, pid);
	if(stat(cmdln, &st) == 0)
		machine_update_unam_gnam(this, st.st_uid, st.st_gid);

	this->pid       = pid;
	this->ppid      = -1;

	return this;
}

void machine_proc_get_more(struct processes *procs)
{
	/* TODO: kernel threads */
	DIR *d = opendir("/proc");
	struct dirent *ent;

	if(!d){
		perror("opendir()");
		exit(1);
	}

	while((errno = 0, ent = readdir(d))){
		int pid;

		if(sscanf(ent->d_name, "%d", &pid) == 1
				&& !proc_get(procs, pid)){
			struct myproc *p = machine_proc_new(pid);

			if(p){
				proc_addto(procs, p);
			}
		}
	}

	if(errno){
		fprintf(stderr, "readdir(): %s\n", strerror(errno));
		exit(1);
	}

	closedir(d);
}

const char *machine_format_memory(struct sysinfo *info)
{
	static char memory_string[128];
	char *p;
	int i;

	p = memory_string;

	for(i=0; i<6; i++)
		p += snprintf(p, (sizeof memory_string) - (p - memory_string),
				"%s %s", format_kbytes(info->memory[i]), memorynames[i]);

	return memory_string;
}

const char *machine_format_cpu_pct(struct sysinfo *info)
{
	static char buf[32];
#ifdef FLOAT_SUPPORT
	snprintf(buf, sizeof buf, "%.1f%%", info->total_cpu_pct);
#else
	snprintf(buf, sizeof buf, "%d%%", info->total_cpu_pct);
#endif
	return buf;
}

const char *machine_proc_display_line(struct myproc *p)
{
	return machine_proc_display_line_default(p);
}

int machine_proc_display_width(void)
{
	return machine_proc_display_width_default();
}
