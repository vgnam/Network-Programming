/*
 * FSMP/4.1 server - shared definitions (progress version).
 */
#ifndef SERVER_H
#define SERVER_H

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <time.h>

#define MAX_LINE 8192            /* One command line, including CRLF */
#define NAME_SIZE 33             /* Username: 32 bytes + '\0' */
#define PASSWORD_SIZE 65         /* Password: 64 bytes + '\0' */
#define MAX_MEMBERS 50           /* Members of one group */
#define GROUP_NAME_SIZE 65       /* Group name: 64 bytes + '\0' */
#define STORAGE "storage"        /* storage/<gid>/ is the root directory of a group */

enum state { NOT_AUTH, AUTHED };

/* Everything the server remembers about the connected client. */
struct session {
    int fd;
    enum state state;
    int quitting;                /* Close the socket: after QUIT or a broken connection */
    char user[NAME_SIZE];        /* Logged-in account, "" if none */
    char address[64];            /* "IP:Port", for the log */
    char request[MAX_LINE];      /* Command being processed, for the log */
};

/* server.c */
void send_all(struct session *s, const char *data, size_t length);
void reply(struct session *s, const char *format, ...);
void reply_code(struct session *s, int code);
void write_log(const struct session *s, const char *result);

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
void cmd_leave(struct session *s, char **arg);
void cmd_kick(struct session *s, char **arg);

/* file.c */
void cmd_mkd(struct session *s, char **arg);
void cmd_dele(struct session *s, char **arg);
void cmd_rename(struct session *s, char **arg);
void cmd_move(struct session *s, char **arg);
void cmd_copy(struct session *s, char **arg);
void cmd_stor(struct session *s, char **arg);
void cmd_retr(struct session *s, char **arg);

#endif
