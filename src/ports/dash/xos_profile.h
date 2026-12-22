/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
#pragma once
#ifndef DASH_BUILTINS_ONLY
#include <sys/types.h>
#include <sys/stat.h>
#include <spawn.h>
#include <stdint.h>
/* FAT has no symbolic links. Keep the adaptation local to this port. */
#define lstat stat
#define HAVE_KILLPG 1
static inline uint32_t xos_htonl(uint32_t value) { return __builtin_bswap32(value); }
#define htonl xos_htonl
ssize_t xos_shell_read(int, void *, size_t);
union node;
struct job;
void xos_job_capture(struct job *, int);
void xos_jobs_cleanup(void);
extern int xos_pipeline_active, xos_pipeline_failed;
void xos_pipeline_begin(void);
int xos_pipeline_finish(int);
int xos_shell_foreground(const int *, unsigned, int);
void xos_shell_cancel(int);
int xos_evalpipe(union node *, int);
int xos_open_anonymous(void);
int xos_seal_anonymous(int);
int xos_shell_execve(const char *, char *const[], char *const[]);
int xos_shell_script(const char *);
void xos_check_tree(union node *);
#ifdef XOS_DASH_GLIBC_PREVIEW
int xos_has_heredoc(union node *);
#endif
#endif
