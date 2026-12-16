/*
 * Files and directories (progress version): MKD, DELE, RENAME, MOVE, COPY, STOR, RETR.
 *
 * A "group path" starts with "/" and is relative to storage/<gid>/.
 * COPY works on files only. A whole file is kept in memory during an upload
 * or a download, so its size is limited to MAX_FILE.
 *
 * TODO: 515/535 for the caller. Any logged-in user can run every command until
 * the access control task covers the file commands.
 */
#include "server.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FILE (10 * 1024 * 1024)      /* 10 MB */
#define BLOCK_SIZE 65536

/* ---------------------------------------------------------------- names and paths */

/* A file or directory name: not empty, not "." or "..", no '/', '"', '\' or control characters. */
static int is_file_name(const char *name)
{
    const unsigned char *p;

    if (name[0] == '\0' || strlen(name) > NAME_MAX ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return 0;
    }
    for (p = (const unsigned char *)name; *p != '\0'; p++) {
        if (*p < 32 || *p == 127 || *p == '/' || *p == '"' || *p == '\\') {
            return 0;
        }
    }
    return 1;
}

/**
 * @function normalize: Check a group path and simplify it ("//a/./b/" becomes "/a/b").
 *
 * @return: 1 if the path is valid, 0 if it must be refused (553).
 */
static int normalize(const char *path, char *result)
{
    char copy[MAX_LINE];
    char *part;
    size_t length = 0;

    if (path[0] != '/' || strlen(path) >= sizeof(copy)) {
        return 0;
    }
    strcpy(copy, path);
    result[0] = '\0';
    for (part = strtok(copy, "/"); part != NULL; part = strtok(NULL, "/")) {
        if (strcmp(part, ".") == 0) {
            continue;
        }
        /* ".." is refused, so a path can never leave the group root. */
        if (!is_file_name(part) || length + strlen(part) + 2 > PATH_MAX - 64) {
            return 0;
        }
        length += (size_t)sprintf(result + length, "/%s", part);
    }
    if (length == 0) {
        strcpy(result, "/");
    }
    return 1;
}

/* The path on the server's disk of a normalized group path. */
static void real_path(long long gid, const char *path, char *result)
{
    snprintf(result, PATH_MAX, "%s/%lld%s", STORAGE, gid, strcmp(path, "/") == 0 ? "" : path);
}

/**
 * @function open_path: The checks shared by the file commands: path syntax, then group.
 *
 * @param path: Receives the simplified group path.
 * @param full: Receives the path on the server's disk.
 *
 * @return: 1 if the caller may continue, 0 if a reply was sent.
 */
static int open_path(struct session *s, const char *gid_text, const char *raw,
                     char *path, char *full)
{
    long long gid = strtoll(gid_text, NULL, 10);
    char root[64];

    if (!normalize(raw, path)) {
        reply_code(s, 553);
        return 0;
    }
    snprintf(root, sizeof(root), "%s/%lld", STORAGE, gid);
    if (access(root, F_OK) != 0) {               /* MKGRP creates the directory */
        reply_code(s, 512);
        return 0;
    }
    real_path(gid, path, full);
    return 1;
}

/* The reply code for the error of the last system call. */
static int error_code(void)
{
    switch (errno) {
    case ENOENT:
        return 514;
    case ENOTDIR:
        return 573;
    case EEXIST:
        return 523;
    case ENAMETOOLONG:
        return 553;
    default:
        return 480;
    }
}

/* Find an existing regular file. Returns 1, or replies and returns 0. */
static int check_file(struct session *s, const char *full, struct stat *info)
{
    if (lstat(full, info) != 0) {
        reply_code(s, error_code());
    } else if (!S_ISREG(info->st_mode)) {
        reply_code(s, 574);
    } else {
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- directories and files */

/* MKD <gid> "<path>" */
void cmd_mkd(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];

    if (!open_path(s, arg[0], arg[1], path, full)) {
        return;
    }
    if (mkdir(full, 0755) != 0) {
        reply_code(s, error_code());
    } else {
        reply(s, "257 \"%s\"", path);
    }
}

/* DELE <gid> "<path>" */
void cmd_dele(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    struct stat info;

    if (open_path(s, arg[0], arg[1], path, full) && check_file(s, full, &info)) {
        reply_code(s, unlink(full) == 0 ? 250 : 480);
    }
}

/* The last step of RENAME and MOVE. It never overwrites an existing target. */
static void move_entry(struct session *s, const char *from, const char *to)
{
    struct stat info;

    if (lstat(to, &info) == 0) {
        reply_code(s, 523);
    } else if (rename(from, to) != 0) {
        reply_code(s, error_code());
    } else {
        reply_code(s, 250);
    }
}

/* RENAME <gid> "<path>" "<new_name>": a file or a directory. */
void cmd_rename(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char target[PATH_MAX + NAME_MAX + 2];
    struct stat info;
    int parent_length;

    if (!is_file_name(arg[2])) {
        reply_code(s, 553);
        return;
    }
    if (!open_path(s, arg[0], arg[1], path, full)) {
        return;
    }
    if (strcmp(path, "/") == 0) {
        reply_code(s, 543);
    } else if (lstat(full, &info) != 0) {
        reply_code(s, error_code());
    } else {
        parent_length = (int)(strrchr(full, '/') - full);
        snprintf(target, sizeof(target), "%.*s/%s", parent_length, full, arg[2]);
        move_entry(s, full, target);
    }
}

/* 1 if "path" is "dir" itself or is inside it. */
static int is_inside(const char *path, const char *dir)
{
    size_t length = strlen(dir);

    if (strcmp(dir, "/") == 0) {
        return 1;
    }
    return strncmp(path, dir, length) == 0 && (path[length] == '\0' || path[length] == '/');
}

/* MOVE <gid> "<source>" "<destination_dir>": a file or a directory, the name stays the same. */
void cmd_move(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char folder[PATH_MAX];
    char folder_full[PATH_MAX];
    char target[2 * PATH_MAX];
    struct stat info;

    if (!open_path(s, arg[0], arg[1], path, full) ||
        !open_path(s, arg[0], arg[2], folder, folder_full)) {
        return;
    }
    if (strcmp(path, "/") == 0) {
        reply_code(s, 543);
    } else if (lstat(full, &info) != 0 || lstat(folder_full, &info) != 0) {
        reply_code(s, error_code());
    } else if (!S_ISDIR(info.st_mode)) {
        reply_code(s, 573);
    } else if (is_inside(folder, path)) {
        reply_code(s, 543);                      /* Into itself or its own subtree */
    } else {
        snprintf(target, sizeof(target), "%s%s", folder_full, strrchr(path, '/'));
        move_entry(s, full, target);
    }
}

/* Copy one file block by block. The destination must not exist. */
static int copy_file(const char *from, const char *to)
{
    char block[BLOCK_SIZE];
    ssize_t count;
    int ok;
    int in = open(from, O_RDONLY);
    int out;

    if (in < 0) {
        return 0;
    }
    out = open(to, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out < 0) {
        close(in);
        return 0;
    }
    while ((count = read(in, block, sizeof(block))) > 0) {
        if (write(out, block, (size_t)count) != count) {
            count = -1;
            break;
        }
    }
    close(in);
    ok = close(out) == 0 && count == 0;
    if (!ok) {
        unlink(to);                              /* Do not leave a half copy */
        errno = EIO;
    }
    return ok;
}

/* COPY <gid> "<source>" "<destination_path>": files only. */
void cmd_copy(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char target[PATH_MAX];
    char target_full[PATH_MAX];
    struct stat info;

    if (!open_path(s, arg[0], arg[1], path, full) ||
        !open_path(s, arg[0], arg[2], target, target_full) ||
        !check_file(s, full, &info)) {
        return;
    }
    if (strcmp(path, target) == 0) {
        reply_code(s, 543);
    } else if (lstat(target_full, &info) == 0) {
        reply_code(s, 523);
    } else if (errno != ENOENT || !copy_file(full, target_full)) {
        reply_code(s, error_code());
    } else {
        reply_code(s, 250);
    }
}

/* ---------------------------------------------------------------- upload and download */

/* Write a new file from memory. Returns 1, or 0 with nothing left on disk. */
static int save_file(const char *full, const char *data, size_t size)
{
    int fd = open(full, O_WRONLY | O_CREAT | O_EXCL, 0644);   /* Never overwrites */
    int ok;

    if (fd < 0) {
        return 0;
    }
    ok = write(fd, data, size) == (ssize_t)size;
    ok = close(fd) == 0 && ok;
    if (!ok) {
        unlink(full);
        errno = EIO;
    }
    return ok;
}

/* STOR <gid> <size> "<path>": reply 150, then receive exactly <size> raw bytes. */
void cmd_stor(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char folder[PATH_MAX];
    struct stat info;
    unsigned long long size = strtoull(arg[1], NULL, 10);
    size_t received = 0;
    char *data;

    if (!open_path(s, arg[0], arg[2], path, full)) {
        return;
    }
    if (lstat(full, &info) == 0) {
        reply_code(s, 523);
        return;
    }
    if (errno != ENOENT) {
        reply_code(s, error_code());
        return;
    }
    strcpy(folder, full);
    *strrchr(folder, '/') = '\0';
    if (lstat(folder, &info) != 0) {
        reply_code(s, 514);
        return;
    }
    data = size <= MAX_FILE ? malloc(size + 1) : NULL;   /* TODO: files of any size */
    if (data == NULL) {
        reply_code(s, 480);
        return;
    }
    reply(s, "150 Ready to receive %llu bytes", size);
    while (received < size) {
        ssize_t count = recv(s->fd, data + received, size - received, 0);

        if (count <= 0) {
            write_log(s, "497 Transfer aborted");
            s->quitting = 1;
            free(data);
            return;
        }
        received += (size_t)count;
    }
    reply_code(s, save_file(full, data, size) ? 226 : error_code());
    free(data);
}

/* RETR <gid> "<path>": reply 150 with the size, then send the raw bytes. */
void cmd_retr(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    struct stat info;
    size_t size;
    char *data;
    int fd;

    if (!open_path(s, arg[0], arg[1], path, full) || !check_file(s, full, &info)) {
        return;
    }
    size = (size_t)info.st_size;
    data = size <= MAX_FILE ? malloc(size + 1) : NULL;   /* TODO: files of any size */
    fd = open(full, O_RDONLY);
    if (data == NULL || fd < 0 || read(fd, data, size) != (ssize_t)size) {
        reply_code(s, 480);
    } else {
        reply(s, "150 Opening data stream for %zu bytes", size);
        send_all(s, data, size);
        if (s->quitting) {
            write_log(s, "497 Transfer aborted");
        } else {
            reply_code(s, 226);
        }
    }
    if (fd >= 0) {
        close(fd);
    }
    free(data);
}
