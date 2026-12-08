#ifndef GIRAOS_ABI_V1_H
#define GIRAOS_ABI_V1_H
/* GiraOS Elite v2.4 (T-23) — Public Userspace ABI v1 (C99 strict / C++20 SDK). */
/* Fonte canonica unica da ABI v1: a numeracao publica (EXIT=1, WRITE=2, ...) e a ABI externa; a numeracao interna 0/1 do kernel quebrava compat com binarios userspace. */
#include <stdint.h>
#include <stddef.h>
#if defined(__cplusplus)
extern "C" {
#endif

#define GIRAOS_ABI_VERSION_MAJOR 1u
#define GIRAOS_ABI_VERSION_MINOR 0u
#define GIRAOS_USER_VA_MAX       0x00007FFFFFFFFFFFULL

typedef uint32_t GiraSyscall;
#define GIRA_SYS_EXIT     ((GiraSyscall)1u)
#define GIRA_SYS_WRITE    ((GiraSyscall)2u)
#define GIRA_SYS_READ     ((GiraSyscall)3u)
#define GIRA_SYS_OPEN     ((GiraSyscall)4u)
#define GIRA_SYS_CLOSE    ((GiraSyscall)5u)
#define GIRA_SYS_TIME_MS  ((GiraSyscall)6u)
#define GIRA_SYS_MAP      ((GiraSyscall)7u)
#define GIRA_SYS_IPC_SEND ((GiraSyscall)8u)
#define GIRA_SYS_IPC_RECV ((GiraSyscall)9u)
/* Syscalls antes so no header interno do kernel, renumeradas para nao colidir com a numeracao publica (YIELD era 2 = WRITE, PLEDGE era 4 = OPEN). */
#define GIRA_SYS_YIELD    ((GiraSyscall)10u)
#define GIRA_SYS_PLEDGE   ((GiraSyscall)11u)
/* CLOCK_MS e o mesmo relogio de TIME_MS (=6): um so numero de relogio na ABI v1. */
#define GIRA_SYS_CLOCK_MS GIRA_SYS_TIME_MS
#define GIRA_SYS_MAX      ((GiraSyscall)11u)

typedef int64_t GiraStatus;
#define GIRA_OK        ((GiraStatus)0)
#define GIRA_ERR_PERM  ((GiraStatus)-1)
#define GIRA_ERR_INVAL ((GiraStatus)-2)
#define GIRA_ERR_FAULT ((GiraStatus)-3)
#define GIRA_ERR_NOSYS ((GiraStatus)-4)
#define GIRA_ERR_NOMEM ((GiraStatus)-5)

#if defined(__cplusplus)
}
#endif

#endif /* GIRAOS_ABI_V1_H */
