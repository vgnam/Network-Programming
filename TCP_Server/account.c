/*
 * Accounts and sessions: REG, LOGIN, PASSWD, QUIT.
 *
 * account.txt holds one account per line: "username password status"
 * (status 1 = active, 0 = disabled), like the homework account file.
 */
#include "server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ACCOUNT_FILE "account.txt"
#define MAX_FAILURES 5        /* Wrong passwords in a row before the account is locked */
#define LOCK_SECONDS 300

struct account {
    char name[NAME_SIZE];
    char password[PASSWORD_SIZE];
    int status;
    int failures;             /* Wrong logins in a row */
    time_t locked_until;
};

static struct account *accounts = NULL;
static int account_count = 0;

/* Username: 3-32 letters, digits, '_' or '.'. */
int is_username(const char *name)
{
    size_t length = strlen(name);

    return length >= 3 && length <= 32 &&
           strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") == length;
}

/* Password: 6-64 printable ASCII characters, no space. */
int is_password(const char *password)
{
    size_t length = strlen(password);
    size_t i;

    for (i = 0; i < length; i++) {
        if (password[i] <= ' ' || password[i] > '~') {
            return 0;
        }
    }
    return length >= 6 && length <= 64;
}

static struct account *find_account(const char *name)
{
    int i;

    for (i = 0; i < account_count; i++) {
        if (strcmp(accounts[i].name, name) == 0) {
            return &accounts[i];
        }
    }
    return NULL;
}

int account_exists(const char *name)
{
    return find_account(name) != NULL;
}

/* Add an account to the list in memory. Returns NULL if there is no memory. */
static struct account *add_account(const char *name, const char *password, int status)
{
    struct account *bigger = realloc(accounts, sizeof(*accounts) * (size_t)(account_count + 1));
    struct account *a;

    if (bigger == NULL) {
        return NULL;
    }
    accounts = bigger;
    a = &accounts[account_count++];
    memset(a, 0, sizeof(*a));
    snprintf(a->name, sizeof(a->name), "%s", name);
    snprintf(a->password, sizeof(a->password), "%s", password);
    a->status = status;
    return a;
}

void load_accounts(void)
{
    char name[NAME_SIZE];
    char password[PASSWORD_SIZE];
    int status;
    FILE *file = fopen(ACCOUNT_FILE, "r");

    if (file == NULL) {
        return;   /* No accounts yet */
    }
    while (fscanf(file, "%32s %64s %d", name, password, &status) == 3) {
        add_account(name, password, status);
    }
    fclose(file);
}

/* Write a new file, then rename it over the old one, so the file is never half written. */
static int save_accounts(void)
{
    FILE *file = fopen(ACCOUNT_FILE ".new", "w");
    int ok = 1;
    int i;

    if (file == NULL) {
        return 0;
    }
    for (i = 0; i < account_count; i++) {
        if (fprintf(file, "%s %s %d\n", accounts[i].name, accounts[i].password,
                    accounts[i].status) < 0) {
            ok = 0;
        }
    }
    if (fclose(file) != 0) {
        ok = 0;
    }
    return ok && rename(ACCOUNT_FILE ".new", ACCOUNT_FILE) == 0;
}

/* REG <username> <password> */
void cmd_reg(struct session *s, char **arg)
{
    if (s->state != NOT_AUTH) {
        reply_code(s, 549);
    } else if (account_exists(arg[0])) {
        reply_code(s, 521);
    } else if (add_account(arg[0], arg[1], 1) == NULL) {
        reply_code(s, 480);
    } else if (!save_accounts()) {
        account_count--;
        reply_code(s, 480);
    } else {
        reply_code(s, 231);
    }
}

/* LOGIN <username> <password> */
void cmd_login(struct session *s, char **arg)
{
    struct account *a;
    int i;

    if (s->state != NOT_AUTH) {
        reply_code(s, 549);
        return;
    }
    a = find_account(arg[0]);
    if (a == NULL) {
        reply_code(s, 531);
        return;
    }
    if (a->locked_until != 0) {
        if (time(NULL) < a->locked_until) {
            reply_code(s, 431);
            return;
        }
        a->locked_until = 0;
        a->failures = 0;
    }
    if (strcmp(a->password, arg[1]) != 0) {
        /* The counter belongs to the account, so reconnecting does not reset it. */
        if (++a->failures >= MAX_FAILURES) {
            a->locked_until = time(NULL) + LOCK_SECONDS;
        }
        reply_code(s, 531);
        return;
    }
    a->failures = 0;
    if (a->status != 1) {
        reply_code(s, 541);
        return;
    }
    for (i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].state != CLOSED && strcmp(sessions[i].user, a->name) == 0) {
            reply_code(s, 529);
            return;
        }
    }
    snprintf(s->user, sizeof(s->user), "%s", a->name);
    s->state = AUTHED;
    reply_code(s, 230);
}

/* PASSWD <old> <new> */
void cmd_passwd(struct session *s, char **arg)
{
    struct account *a = find_account(s->user);
    char old[PASSWORD_SIZE];

    if (a == NULL || strcmp(a->password, arg[0]) != 0) {
        reply_code(s, 531);
        return;
    }
    memcpy(old, a->password, sizeof(old));
    snprintf(a->password, sizeof(a->password), "%s", arg[1]);
    if (!save_accounts()) {
        memcpy(a->password, old, sizeof(old));
        reply_code(s, 480);
    } else {
        reply_code(s, 232);
    }
}

/* QUIT: reply, then release the session and close the socket. */
void cmd_quit(struct session *s, char **arg)
{
    (void)arg;
    reply_code(s, 221);
    s->quitting = 1;
}
