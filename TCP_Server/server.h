/*
 * FSMP/4.2 server - shared definitions.
 *
 *   server.c   sockets, poll(), line/raw mode, command dispatch, replies, log
 *   account.c  REG, LOGIN, PASSWD, QUIT
 *   group.c    the 14 group commands
 *   file.c     the 9 file and directory commands
 */
#ifndef SERVER_H
#define SERVER_H

#define _POSIX_C_SOURCE 200809L

#include <limits.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

/* Constants of the protocol (section 0).
 * The first three can be changed at build time, for example -DIDLE_TIMEOUT=5 (for testing). */
#ifndef MAX_CLIENTS
#define MAX_CLIENTS 100          /* More clients get reply 469 */
#endif
#ifndef IDLE_TIMEOUT
#define IDLE_TIMEOUT 600         /* Seconds without a complete command line -> 499 */
#endif
#ifndef TRANSFER_TIMEOUT
#define TRANSFER_TIMEOUT 60      /* Seconds without file data -> close the connection */
#endif

#define MAX_LINE 8192            /* One command line, including CRLF */
#define MAX_MEMBERS 50           /* Members of one group, with the leader */
#define LOGIN_MAX_FAIL 5         /* Wrong passwords in a row before the account is locked */
#define LOCK_DURATION 300        /* Seconds an account stays locked */

#define BLOCK_SIZE 65536         /* File data is moved in blocks of this size */
#define NAME_SIZE 33             /* Username: 32 bytes + '\0' */
#define PASSWORD_SIZE 65         /* Password: 64 bytes + '\0' */
#define GROUP_NAME_SIZE 65       /* Group name: 64 bytes + '\0' */
#define STORAGE "storage"        /* storage/<gid>/ is the root directory of a group */
#define TEMP_DIR "storage/tmp"   /* Uploads are written here before they are committed */

/* The five states of a connection (section 8.1 of the protocol). */
enum state { CLOSED, NOT_AUTH, AUTHED, RAW_RECV, RAW_SEND };

/* A growing byte buffer. */
struct text {
    char *data;
    size_t length;
};

/* Everything the server remembers about one connected client. */
struct session {
    int fd;
    enum state state;
    int quitting;                 /* Close the socket after the last reply is sent */
    int discarding;               /* Skipping the rest of a line that is too long */
    time_t last_active;           /* For timeouts */
    char address[64];             /* "IP:Port", for the log */
    char user[NAME_SIZE];         /* Logged-in account, "" if none */
    char request[MAX_LINE];       /* Command being processed, for the log */
    char in[BLOCK_SIZE];          /* Bytes received but not processed yet */
    size_t in_length;
    struct text out;              /* Output queue: bytes waiting to be sent */
    size_t out_sent;
    /* File transfer (RAW_RECV / RAW_SEND) */
    int file_fd;
    unsigned long long size;      /* Size of the whole file */
    unsigned long long remaining; /* Raw bytes still to receive or send */
    char temp_path[64];           /* Temporary file of an upload */
    /* Paths in use by a transfer (path) or by a COPY/RMD job (path and path2) */
    long long gid;
    char path[PATH_MAX];
    char path2[PATH_MAX];
    pid_t job;                    /* Child process running COPY/RMD, 0 if none */
};

extern struct session sessions[MAX_CLIENTS];

/* server.c */
void reply(struct session *s, const char *format, ...);
void reply_code(struct session *s, int code);
void reply_list(struct session *s, int count, const struct text *records);
int text_add(struct text *text, const char *data, size_t length);
int text_printf(struct text *text, const char *format, ...);
void write_log(const char *address, const char *user, const char *request, const char *result);
void drop_session(struct session *s, int timeout);
void serve(struct session *s);

/* account.c */
void load_accounts(void);
int is_username(const char *name);
int is_password(const char *password);
int account_exists(const char *name);
void cmd_reg(struct session *s, char **arg);
void cmd_login(struct session *s, char **arg);
void cmd_passwd(struct session *s, char **arg);
void cmd_quit(struct session *s, char **arg);

/* group.c */
void load_groups(void);
int require_group(struct session *s, const char *gid_text, int need_leader, long long *gid);
void cmd_mkgrp(struct session *s, char **arg);
void cmd_lsgrp(struct session *s, char **arg);
void cmd_members(struct session *s, char **arg);
void cmd_join(struct session *s, char **arg);
void cmd_requests(struct session *s, char **arg);
void cmd_approve(struct session *s, char **arg);
void cmd_reject(struct session *s, char **arg);
void cmd_invite(struct session *s, char **arg);
void cmd_invitations(struct session *s, char **arg);
void cmd_acceptinv(struct session *s, char **arg);
void cmd_rejectinv(struct session *s, char **arg);
void cmd_leave(struct session *s, char **arg);
void cmd_kick(struct session *s, char **arg);
void cmd_transferlead(struct session *s, char **arg);

/* file.c */
void cmd_list(struct session *s, char **arg);
void cmd_mkd(struct session *s, char **arg);
void cmd_rmd(struct session *s, char **arg);
void cmd_dele(struct session *s, char **arg);
void cmd_rename(struct session *s, char **arg);
void cmd_move(struct session *s, char **arg);
void cmd_copy(struct session *s, char **arg);
void cmd_stor(struct session *s, char **arg);
void cmd_retr(struct session *s, char **arg);
int receive_step(struct session *s);
void send_step(struct session *s);
void check_job(struct session *s);
int group_busy(long long gid);
int remove_group_files(long long gid);

#endif
