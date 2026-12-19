/*
 * Groups: MKGRP, LSGRP, MEMBERS, JOIN, REQUESTS, APPROVE, REJECT, INVITE,
 * INVITATIONS, ACCEPTINV, REJECTINV, LEAVE, KICK, TRANSFERLEAD.
 *
 * Three simple lists are kept in memory and saved to group.txt after every change:
 * groups, members, and pending records (a join request or an invitation).
 * A user has at most ONE pending record for a group.
 */
#include "server.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define GROUP_FILE "group.txt"

struct group {
    long long gid;
    char name[GROUP_NAME_SIZE];
    char leader[NAME_SIZE];
};

struct member {
    long long gid;
    char user[NAME_SIZE];
    long long joined_at;
};

struct pending {
    long long gid;
    char user[NAME_SIZE];       /* The user who wants to join, or is invited */
    char invited_by[NAME_SIZE]; /* "-" for a join request */
    int is_invite;              /* 1 = invitation, 0 = join request */
    long long at;
};

static struct group *groups = NULL;
static struct member *members = NULL;
static struct pending *pendings = NULL;
static int group_count = 0;
static int member_count = 0;
static int pending_count = 0;
static long long next_gid = 1;

/* Make an array one element longer. */
static void *grow(void *array, int count, size_t size)
{
    void *bigger = realloc(array, size * (size_t)(count + 1));

    if (bigger == NULL) {
        perror("Out of memory");
        exit(EXIT_FAILURE);
    }
    return bigger;
}

static void add_group(long long gid, const char *leader, const char *name)
{
    struct group *g;

    groups = grow(groups, group_count, sizeof(*groups));
    g = &groups[group_count++];
    g->gid = gid;
    snprintf(g->leader, sizeof(g->leader), "%s", leader);
    snprintf(g->name, sizeof(g->name), "%s", name);
}

static void add_member(long long gid, const char *user, long long joined_at)
{
    struct member *m;

    members = grow(members, member_count, sizeof(*members));
    m = &members[member_count++];
    m->gid = gid;
    snprintf(m->user, sizeof(m->user), "%s", user);
    m->joined_at = joined_at;
}

static void add_pending(long long gid, const char *user, const char *invited_by,
                        int is_invite, long long at)
{
    struct pending *p;

    pendings = grow(pendings, pending_count, sizeof(*pendings));
    p = &pendings[pending_count++];
    p->gid = gid;
    snprintf(p->user, sizeof(p->user), "%s", user);
    snprintf(p->invited_by, sizeof(p->invited_by), "%s", invited_by);
    p->is_invite = is_invite;
    p->at = at;
}

static struct group *find_group(long long gid)
{
    int i;

    for (i = 0; i < group_count; i++) {
        if (groups[i].gid == gid) {
            return &groups[i];
        }
    }
    return NULL;
}

static struct member *find_member(long long gid, const char *user)
{
    int i;

    for (i = 0; i < member_count; i++) {
        if (members[i].gid == gid && strcmp(members[i].user, user) == 0) {
            return &members[i];
        }
    }
    return NULL;
}

static struct pending *find_pending(long long gid, const char *user)
{
    int i;

    for (i = 0; i < pending_count; i++) {
        if (pendings[i].gid == gid && strcmp(pendings[i].user, user) == 0) {
            return &pendings[i];
        }
    }
    return NULL;
}

static int count_members(long long gid)
{
    int count = 0;
    int i;

    for (i = 0; i < member_count; i++) {
        count += members[i].gid == gid;
    }
    return count;
}

/* Delete by moving the last element into the empty place. */
static void remove_member(struct member *m)
{
    *m = members[--member_count];
}

static void remove_pending(struct pending *p)
{
    *p = pendings[--pending_count];
}

/* Read group.txt: lines N (next gid), G (group), M (member), P (pending). */
void load_groups(void)
{
    char line[256];
    char user[NAME_SIZE];
    char by[NAME_SIZE];
    long long gid;
    long long at;
    int is_invite;
    int used;
    FILE *file = fopen(GROUP_FILE, "r");

    group_count = member_count = pending_count = 0;
    next_gid = 1;
    if (file == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), file) != NULL) {
        if (sscanf(line, "N %lld", &gid) == 1) {
            next_gid = gid;
        } else if (sscanf(line, "G %lld %32s%n", &gid, user, &used) == 2) {
            /* The name is the rest of the line: it may contain spaces. */
            line[strcspn(line, "\n")] = '\0';
            add_group(gid, user, line + used + 1);
        } else if (sscanf(line, "M %lld %32s %lld", &gid, user, &at) == 3) {
            add_member(gid, user, at);
        } else if (sscanf(line, "P %lld %32s %32s %d %lld", &gid, user, by, &is_invite, &at) == 5) {
            add_pending(gid, user, by, is_invite, at);
        }
    }
    fclose(file);
}

static int save_groups(void)
{
    FILE *file = fopen(GROUP_FILE ".new", "w");
    int ok;
    int i;

    if (file == NULL) {
        return 0;
    }
    fprintf(file, "N %lld\n", next_gid);
    for (i = 0; i < group_count; i++) {
        fprintf(file, "G %lld %s %s\n", groups[i].gid, groups[i].leader, groups[i].name);
    }
    for (i = 0; i < member_count; i++) {
        fprintf(file, "M %lld %s %lld\n", members[i].gid, members[i].user, members[i].joined_at);
    }
    for (i = 0; i < pending_count; i++) {
        fprintf(file, "P %lld %s %s %d %lld\n", pendings[i].gid, pendings[i].user,
                pendings[i].invited_by, pendings[i].is_invite, pendings[i].at);
    }
    ok = !ferror(file);
    if (fclose(file) != 0) {
        ok = 0;
    }
    return ok && rename(GROUP_FILE ".new", GROUP_FILE) == 0;
}

/* Save the change and reply. If saving fails, go back to the saved data. */
static void save_and_reply(struct session *s, int code)
{
    if (save_groups()) {
        reply_code(s, code);
    } else {
        load_groups();
        reply_code(s, 480);
    }
}

/**
 * @function require_group: The permission checks shared by many commands.
 *
 * Replies 512 (no such group), then 535 for a leader command if the caller is not
 * the leader, or 515 for a member command if the caller is not a member.
 * Membership is checked on every command and never cached.
 *
 * @return: 1 if the caller may continue (gid is filled in), 0 if a reply was sent.
 */
int require_group(struct session *s, const char *gid_text, int need_leader, long long *gid)
{
    struct group *g;

    *gid = strtoll(gid_text, NULL, 10);
    g = find_group(*gid);
    if (g == NULL) {
        reply_code(s, 512);
    } else if (need_leader && strcmp(g->leader, s->user) != 0) {
        reply_code(s, 535);
    } else if (find_member(*gid, s->user) == NULL) {
        reply_code(s, 515);
    } else {
        return 1;
    }
    return 0;
}

/* Group name: 1-64 bytes of valid UTF-8, without '/', '\' or control characters,
 * and without a space at the beginning or the end. */
static int is_group_name(const char *name)
{
    const unsigned char *p = (const unsigned char *)name;
    size_t length = strlen(name);

    if (length < 1 || length > 64 || name[0] == ' ' || name[length - 1] == ' ') {
        return 0;
    }
    while (*p != '\0') {
        unsigned int c = *p++;
        int extra = 0;

        if (c < 32 || c == 127 || c == '/' || c == '\\') {
            return 0;
        }
        if (c >= 0x80) {
            if (c >= 0xC2 && c <= 0xDF) {
                extra = 1;
            } else if (c >= 0xE0 && c <= 0xEF) {
                extra = 2;
            } else if (c >= 0xF0 && c <= 0xF4) {
                extra = 3;
            } else {
                return 0;
            }
            /* Reject overlong forms, surrogates, too large values and C1 controls. */
            if ((c == 0xE0 && *p < 0xA0) || (c == 0xED && *p > 0x9F) ||
                (c == 0xF0 && *p < 0x90) || (c == 0xF4 && *p > 0x8F) ||
                (c == 0xC2 && *p < 0xA0)) {
                return 0;
            }
            while (extra-- > 0) {
                if ((*p & 0xC0) != 0x80) {
                    return 0;
                }
                p++;
            }
        }
    }
    return 1;
}

/* MKGRP "<group_name>" */
void cmd_mkgrp(struct session *s, char **arg)
{
    char root[64];
    long long gid = next_gid;
    int i;

    if (!is_group_name(arg[0])) {
        reply_code(s, 552);
        return;
    }
    for (i = 0; i < group_count; i++) {
        if (strcmp(groups[i].name, arg[0]) == 0) {
            reply_code(s, 522);
            return;
        }
    }
    snprintf(root, sizeof(root), "%s/%lld", STORAGE, gid);
    if (mkdir(root, 0755) != 0 && errno != EEXIST) {
        reply_code(s, 480);
        return;
    }
    next_gid++;
    add_group(gid, s->user, arg[0]);
    add_member(gid, s->user, (long long)time(NULL));
    if (save_groups()) {
        reply(s, "247 %lld", gid);
    } else {
        load_groups();
        reply_code(s, 480);
    }
}

/* LSGRP: <gid> <n_members> <leader> <MEMBER/LEADER/NONE> <group_name> */
void cmd_lsgrp(struct session *s, char **arg)
{
    struct text records = {NULL, 0};
    int i;

    (void)arg;
    for (i = 0; i < group_count; i++) {
        const char *role = strcmp(groups[i].leader, s->user) == 0 ? "LEADER"
                           : find_member(groups[i].gid, s->user) != NULL ? "MEMBER" : "NONE";

        if (!text_printf(&records, "%lld %d %s %s %s\r\n", groups[i].gid,
                         count_members(groups[i].gid), groups[i].leader, role, groups[i].name)) {
            free(records.data);
            reply_code(s, 480);
            return;
        }
    }
    reply_list(s, group_count, &records);
    free(records.data);
}

/* MEMBERS <gid>: <LEADER/MEMBER> <joined_at> <username> */
void cmd_members(struct session *s, char **arg)
{
    struct text records = {NULL, 0};
    long long gid;
    int count = 0;
    int i;

    if (!require_group(s, arg[0], 0, &gid)) {
        return;
    }
    for (i = 0; i < member_count; i++) {
        if (members[i].gid != gid) {
            continue;
        }
        if (!text_printf(&records, "%s %lld %s\r\n",
                         strcmp(find_group(gid)->leader, members[i].user) == 0 ? "LEADER" : "MEMBER",
                         members[i].joined_at, members[i].user)) {
            free(records.data);
            reply_code(s, 480);
            return;
        }
        count++;
    }
    reply_list(s, count, &records);
    free(records.data);
}

/* JOIN <gid> */
void cmd_join(struct session *s, char **arg)
{
    long long gid = strtoll(arg[0], NULL, 10);

    if (find_group(gid) == NULL) {
        reply_code(s, 512);
    } else if (find_member(gid, s->user) != NULL) {
        reply_code(s, 525);
    } else if (find_pending(gid, s->user) != NULL) {
        reply_code(s, 526);
    } else {
        add_pending(gid, s->user, "-", 0, (long long)time(NULL));
        save_and_reply(s, 260);
    }
}

/* REQUESTS <gid>: <requested_at> <username> */
void cmd_requests(struct session *s, char **arg)
{
    struct text records = {NULL, 0};
    long long gid;
    int count = 0;
    int i;

    if (!require_group(s, arg[0], 1, &gid)) {
        return;
    }
    for (i = 0; i < pending_count; i++) {
        if (pendings[i].gid != gid || pendings[i].is_invite) {
            continue;
        }
        if (!text_printf(&records, "%lld %s\r\n", pendings[i].at, pendings[i].user)) {
            free(records.data);
            reply_code(s, 480);
            return;
        }
        count++;
    }
    reply_list(s, count, &records);
    free(records.data);
}

/* Turn a pending record into a membership (APPROVE and ACCEPTINV). */
static void join_group(struct session *s, struct pending *p)
{
    if (count_members(p->gid) >= MAX_MEMBERS) {
        reply_code(s, 562);
        return;
    }
    add_member(p->gid, p->user, (long long)time(NULL));
    remove_pending(p);
    save_and_reply(s, 240);
}

/* APPROVE <gid> <username> */
void cmd_approve(struct session *s, char **arg)
{
    struct pending *p;
    long long gid;

    if (!require_group(s, arg[0], 1, &gid)) {
        return;
    }
    p = find_pending(gid, arg[1]);
    if (!account_exists(arg[1])) {
        reply_code(s, 511);
    } else if (find_member(gid, arg[1]) != NULL) {
        reply_code(s, 525);
    } else if (p == NULL || p->is_invite) {
        reply_code(s, 516);
    } else {
        join_group(s, p);
    }
}

/* REJECT <gid> <username> */
void cmd_reject(struct session *s, char **arg)
{
    struct pending *p;
    long long gid;

    if (!require_group(s, arg[0], 1, &gid)) {
        return;
    }
    p = find_pending(gid, arg[1]);
    if (!account_exists(arg[1])) {
        reply_code(s, 511);
    } else if (p == NULL || p->is_invite) {
        reply_code(s, 516);
    } else {
        remove_pending(p);
        save_and_reply(s, 240);
    }
}

/* INVITE <gid> <username>: a pending join request is replaced by the invitation. */
void cmd_invite(struct session *s, char **arg)
{
    struct pending *p;
    long long gid;

    if (!require_group(s, arg[0], 1, &gid)) {
        return;
    }
    p = find_pending(gid, arg[1]);
    if (!account_exists(arg[1])) {
        reply_code(s, 511);
    } else if (find_member(gid, arg[1]) != NULL) {
        reply_code(s, 525);
    } else if (p != NULL && p->is_invite) {
        reply_code(s, 526);
    } else {
        if (p != NULL) {
            remove_pending(p);
        }
        add_pending(gid, arg[1], s->user, 1, (long long)time(NULL));
        save_and_reply(s, 261);
    }
}

/* INVITATIONS: <gid> <invited_by> <invited_at> <group_name> */
void cmd_invitations(struct session *s, char **arg)
{
    struct text records = {NULL, 0};
    int count = 0;
    int i;

    (void)arg;
    for (i = 0; i < pending_count; i++) {
        if (!pendings[i].is_invite || strcmp(pendings[i].user, s->user) != 0) {
            continue;
        }
        if (!text_printf(&records, "%lld %s %lld %s\r\n", pendings[i].gid, pendings[i].invited_by,
                         pendings[i].at, find_group(pendings[i].gid)->name)) {
            free(records.data);
            reply_code(s, 480);
            return;
        }
        count++;
    }
    reply_list(s, count, &records);
    free(records.data);
}

/* ACCEPTINV <gid> */
void cmd_acceptinv(struct session *s, char **arg)
{
    long long gid = strtoll(arg[0], NULL, 10);
    struct pending *p = find_pending(gid, s->user);

    if (find_group(gid) == NULL) {
        reply_code(s, 512);
    } else if (find_member(gid, s->user) != NULL) {
        reply_code(s, 525);
    } else if (p == NULL || !p->is_invite) {
        reply_code(s, 516);
    } else {
        join_group(s, p);
    }
}

/* REJECTINV <gid> */
void cmd_rejectinv(struct session *s, char **arg)
{
    long long gid = strtoll(arg[0], NULL, 10);
    struct pending *p = find_pending(gid, s->user);

    if (find_group(gid) == NULL) {
        reply_code(s, 512);
    } else if (p == NULL || !p->is_invite) {
        reply_code(s, 516);
    } else {
        remove_pending(p);
        save_and_reply(s, 240);
    }
}

/* Delete a group with its files, members, requests and invitations. */
static void delete_group(struct session *s, long long gid)
{
    struct group *g;
    int i;

    if (group_busy(gid)) {
        reply_code(s, 443);   /* The client may try again later */
        return;
    }
    if (!remove_group_files(gid)) {
        reply_code(s, 480);
        return;
    }
    for (i = member_count - 1; i >= 0; i--) {
        if (members[i].gid == gid) {
            remove_member(&members[i]);
        }
    }
    for (i = pending_count - 1; i >= 0; i--) {
        if (pendings[i].gid == gid) {
            remove_pending(&pendings[i]);
        }
    }
    g = find_group(gid);            /* Find it before group_count changes */
    *g = groups[--group_count];
    save_and_reply(s, 240);
}

/* LEAVE <gid>: the leader may leave only when nobody else is left. */
void cmd_leave(struct session *s, char **arg)
{
    long long gid;

    if (!require_group(s, arg[0], 0, &gid)) {
        return;
    }
    if (strcmp(find_group(gid)->leader, s->user) != 0) {
        remove_member(find_member(gid, s->user));
        save_and_reply(s, 240);
    } else if (count_members(gid) > 1) {
        reply_code(s, 545);
    } else {
        delete_group(s, gid);
    }
}

/* KICK <gid> <username> */
void cmd_kick(struct session *s, char **arg)
{
    struct member *m;
    long long gid;

    if (!require_group(s, arg[0], 1, &gid)) {
        return;
    }
    m = find_member(gid, arg[1]);
    if (!account_exists(arg[1])) {
        reply_code(s, 511);
    } else if (m == NULL) {
        reply_code(s, 515);
    } else if (strcmp(arg[1], s->user) == 0) {
        reply_code(s, 545);
    } else {
        remove_member(m);
        save_and_reply(s, 240);
    }
}

/* TRANSFERLEAD <gid> <username>: the old leader becomes a normal member. */
void cmd_transferlead(struct session *s, char **arg)
{
    long long gid;

    if (!require_group(s, arg[0], 1, &gid)) {
        return;
    }
    if (!account_exists(arg[1])) {
        reply_code(s, 511);
    } else if (find_member(gid, arg[1]) == NULL) {
        reply_code(s, 515);
    } else if (strcmp(arg[1], s->user) == 0) {
        reply_code(s, 545);
    } else {
        struct group *g = find_group(gid);

        snprintf(g->leader, sizeof(g->leader), "%s", arg[1]);
        save_and_reply(s, 240);
    }
}
