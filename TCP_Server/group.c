/*
 * Groups (progress version): MKGRP and the permission check.
 *
 * The lists are kept in memory and saved to group.txt after every change.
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

static struct group *groups = NULL;
static struct member *members = NULL;
static int group_count = 0;
static int member_count = 0;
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

/* Read group.txt: lines N (next gid), G (group), M (member). */
void load_groups(void)
{
    char line[256];
    char user[NAME_SIZE];
    long long gid;
    long long at;
    int used;
    FILE *file = fopen(GROUP_FILE, "r");

    group_count = member_count = 0;
    next_gid = 1;
    if (file == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), file) != NULL) {
        if (sscanf(line, "N %lld", &gid) == 1) {
            next_gid = gid;
        } else if (sscanf(line, "G %lld %32s%n", &gid, user, &used) == 2) {
            /* The name is the rest of the line: it may start with spaces. */
            line[strcspn(line, "\n")] = '\0';
            add_group(gid, user, line + used + 1);
        } else if (sscanf(line, "M %lld %32s %lld", &gid, user, &at) == 3) {
            add_member(gid, user, at);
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
    ok = !ferror(file);
    if (fclose(file) != 0) {
        ok = 0;
    }
    return ok && rename(GROUP_FILE ".new", GROUP_FILE) == 0;
}

/**
 * @function require_group: The permission checks shared by the group commands.
 *
 * Replies 512 (no such group), 515 (not a member) or 535 (not the leader).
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
    } else if (find_member(*gid, s->user) == NULL) {
        reply_code(s, 515);
    } else if (need_leader && strcmp(g->leader, s->user) != 0) {
        reply_code(s, 535);
    } else {
        return 1;
    }
    return 0;
}

/* Group name: 1-64 bytes of valid UTF-8, without '/', '"', '\' or control characters. */
static int is_group_name(const char *name)
{
    const unsigned char *p = (const unsigned char *)name;
    size_t length = strlen(name);

    if (length < 1 || length > 64) {
        return 0;
    }
    while (*p != '\0') {
        unsigned int c = *p++;
        int extra = 0;

        if (c < 32 || c == 127 || c == '/' || c == '"' || c == '\\') {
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
