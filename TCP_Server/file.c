/*
 * Files and directories: LIST, MKD, RMD, DELE, RENAME, MOVE, COPY, STOR, RETR.
 *
 * A "group path" starts with "/" and is relative to storage/<gid>/.
 * COPY and RMD may take a long time, so they run in a child process (fork)
 * and the server keeps serving the other clients.
 */
#include "server.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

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
 * @function check_path: Every directory above the target must exist,
 *                       and no part of the path may be a symbolic link.
 *
 * @param need_dir: 1 if the target itself must also be an existing directory.
 *
 * @return: 0 if fine, otherwise the reply code 513, 573 or 553.
 */
static int check_path(long long gid, const char *path, int need_dir)
{
    char full[PATH_MAX];
    struct stat info;
    char *slash;

    real_path(gid, path, full);
    slash = full + strlen(STORAGE) + 1;          /* Start at "<gid>/..." */
    slash = strchr(slash, '/');
    while (slash != NULL) {
        char *next = strchr(slash + 1, '/');

        if (next != NULL) {
            *next = '\0';
        }
        if (lstat(full, &info) == 0) {
            if (S_ISLNK(info.st_mode)) {
                return 553;
            }
            if ((next != NULL || need_dir) && !S_ISDIR(info.st_mode)) {
                return 573;
            }
        } else if (next != NULL || need_dir) {
            return 513;
        }
        if (next != NULL) {
            *next = '/';
        }
        slash = next;
    }
    return 0;
}

/**
 * @function open_path: The checks shared by the commands with one path, in protocol order:
 *                      path syntax, group and role, then the directories on the path.
 *
 * @param need_dir: 1 if the path must be an existing directory.
 *
 * @return: 1 if the caller may continue, 0 if a reply was sent.
 */
static int open_path(struct session *s, const char *gid_text, const char *raw, int need_leader,
                     int need_dir, long long *gid, char *path, char *full)
{
    int code;

    if (!normalize(raw, path)) {
        reply_code(s, 553);
        return 0;
    }
    if (!require_group(s, gid_text, need_leader, gid)) {
        return 0;
    }
    code = check_path(*gid, path, need_dir);
    if (code != 0) {
        reply_code(s, code);
        return 0;
    }
    real_path(*gid, path, full);
    return 1;
}

/* ---------------------------------------------------------------- busy resources */

/* 1 if "path" is "dir" itself or is inside it. */
static int is_inside(const char *path, const char *dir)
{
    size_t length = strlen(dir);

    if (strcmp(dir, "/") == 0) {
        return 1;
    }
    return strncmp(path, dir, length) == 0 && (path[length] == '\0' || path[length] == '/');
}

/* 1 if an upload or download is using "path" or something inside it (443 or 444). */
static int transfer_busy(long long gid, const char *path)
{
    int i;

    for (i = 0; i < MAX_CLIENTS; i++) {
        const struct session *s = &sessions[i];

        if ((s->state == RAW_RECV || s->state == RAW_SEND) && s->gid == gid &&
            is_inside(s->path, path)) {
            return 1;
        }
    }
    return 0;
}

/* 1 if "path" is inside a tree locked by a running COPY/RMD job (443). */
static int is_locked(long long gid, const char *path)
{
    int i;

    for (i = 0; i < MAX_CLIENTS; i++) {
        const struct session *s = &sessions[i];

        if (s->state != CLOSED && s->job != 0 && s->gid == gid &&
            (is_inside(path, s->path) || (s->path2[0] != '\0' && is_inside(path, s->path2)))) {
            return 1;
        }
    }
    return 0;
}

/* 1 if "path" already exists, or an unfinished upload has reserved this name (523). */
static int is_taken(long long gid, const char *path)
{
    char full[PATH_MAX];
    struct stat info;
    int i;

    real_path(gid, path, full);
    if (lstat(full, &info) == 0) {
        return 1;
    }
    for (i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].state == RAW_RECV && sessions[i].gid == gid &&
            strcmp(sessions[i].path, path) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Used before a group is deleted. Only the leader can start a COPY/RMD job, and a leader
 * has one session with one command at a time, so no job can be running now. */
int group_busy(long long gid)
{
    return transfer_busy(gid, "/");
}

/* ---------------------------------------------------------------- whole directory trees */

/* Append "/name" to a path buffer of PATH_MAX bytes. */
static int append_name(char *path, const char *name)
{
    size_t length = strlen(path);

    if (length + strlen(name) + 2 > PATH_MAX) {
        return 0;
    }
    sprintf(path + length, "/%s", name);
    return 1;
}

/* Delete a file or a directory with everything inside. "path" is a PATH_MAX buffer. */
static int remove_tree(char *path)
{
    struct stat info;
    struct dirent *entry;
    size_t length = strlen(path);
    int ok = 1;
    DIR *dir;

    if (lstat(path, &info) != 0) {
        return errno == ENOENT;
    }
    if (!S_ISDIR(info.st_mode)) {
        return unlink(path) == 0;
    }
    dir = opendir(path);
    if (dir == NULL) {
        return 0;
    }
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        if (!append_name(path, entry->d_name) || !remove_tree(path)) {
            ok = 0;
        }
        path[length] = '\0';
    }
    closedir(dir);
    return rmdir(path) == 0 && ok;
}

/* Copy one file block by block. The destination must not exist. */
static int copy_file(const char *from, const char *to)
{
    char block[BLOCK_SIZE];
    ssize_t count = -1;
    int in = open(from, O_RDONLY);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL, 0644);

    if (in >= 0 && out >= 0) {
        while ((count = read(in, block, sizeof(block))) > 0) {
            if (write(out, block, (size_t)count) != count) {
                count = -1;
                break;
            }
        }
    }
    if (in >= 0) {
        close(in);
    }
    if (out >= 0 && close(out) != 0) {
        count = -1;
    }
    return count == 0;
}

/* Copy a file or a directory tree. "from" and "to" are PATH_MAX buffers. */
static int copy_tree(char *from, char *to)
{
    struct stat info;
    struct dirent *entry;
    size_t from_length = strlen(from);
    size_t to_length = strlen(to);
    int ok = 1;
    DIR *dir;

    if (lstat(from, &info) != 0) {
        return 0;
    }
    if (S_ISREG(info.st_mode)) {
        return copy_file(from, to);
    }
    if (!S_ISDIR(info.st_mode)) {
        return 1;                                /* Symbolic links are not copied */
    }
    if (mkdir(to, 0755) != 0 || (dir = opendir(from)) == NULL) {
        return 0;
    }
    while (ok && (entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        ok = append_name(from, entry->d_name) && append_name(to, entry->d_name) &&
             copy_tree(from, to);
        from[from_length] = '\0';
        to[to_length] = '\0';
    }
    closedir(dir);
    return ok;
}

int remove_group_files(long long gid)
{
    char root[PATH_MAX];

    real_path(gid, "/", root);
    return remove_tree(root);
}

/* ---------------------------------------------------------------- COPY/RMD jobs */

/* Run "delete from" (to == NULL) or "copy from to" in a child process. */
static void start_job(struct session *s, long long gid, const char *path, const char *path2,
                      char *from, char *to)
{
    pid_t pid = fork();

    if (pid < 0) {
        reply_code(s, 480);
        return;
    }
    if (pid == 0) {
        int ok;
        int i;

        for (i = 0; i < MAX_CLIENTS; i++) {      /* The child does not need the sockets */
            if (sessions[i].state != CLOSED) {
                close(sessions[i].fd);
            }
        }
        if (to == NULL) {
            ok = remove_tree(from);
        } else {
            ok = copy_tree(from, to);
            if (!ok) {
                remove_tree(to);                 /* Do not leave a half copy */
            }
        }
        _exit(ok ? 0 : 1);
    }
    s->job = pid;
    s->gid = gid;
    snprintf(s->path, sizeof(s->path), "%s", path);
    snprintf(s->path2, sizeof(s->path2), "%s", path2);
}

/* Called by the main loop: reply when the job of this session has finished. */
void check_job(struct session *s)
{
    int status;

    if (waitpid(s->job, &status, WNOHANG) == 0) {
        return;
    }
    s->job = 0;
    s->last_active = time(NULL);
    reply_code(s, WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 250 : 480);
    serve(s);
}

/* ---------------------------------------------------------------- commands */

/* LIST <gid> "<path>": <D/F> <size> <mtime> <name> */
void cmd_list(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    struct text records = {NULL, 0};
    struct dirent *entry;
    struct stat info;
    long long gid;
    size_t length;
    int count = 0;
    int ok = 1;
    DIR *dir;

    if (!open_path(s, arg[0], arg[1], 0, 1, &gid, path, full)) {
        return;
    }
    if (is_locked(gid, path)) {
        reply_code(s, 443);
        return;
    }
    dir = opendir(full);
    if (dir == NULL) {
        reply_code(s, 480);
        return;
    }
    length = strlen(full);
    while (ok && (entry = readdir(dir)) != NULL) {
        /* Skip ".", "..", invalid names and everything that is not a file or directory. */
        if (!is_file_name(entry->d_name) || !append_name(full, entry->d_name)) {
            continue;
        }
        if (lstat(full, &info) == 0 && (S_ISDIR(info.st_mode) || S_ISREG(info.st_mode))) {
            ok = text_printf(&records, "%c %lld %lld %s\r\n", S_ISDIR(info.st_mode) ? 'D' : 'F',
                             S_ISDIR(info.st_mode) ? 0LL : (long long)info.st_size,
                             (long long)info.st_mtime, entry->d_name);
            count++;
        }
        full[length] = '\0';
    }
    closedir(dir);
    if (ok) {
        reply_list(s, count, &records);
    } else {
        reply_code(s, 480);
    }
    free(records.data);
}

/* MKD <gid> "<path>" */
void cmd_mkd(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    long long gid;

    if (!open_path(s, arg[0], arg[1], 0, 0, &gid, path, full)) {
        return;
    }
    if (is_taken(gid, path)) {
        reply_code(s, 523);
    } else if (is_locked(gid, path)) {
        reply_code(s, 443);
    } else if (mkdir(full, 0755) != 0) {
        reply_code(s, errno == ENAMETOOLONG ? 553 : 480);
    } else {
        reply(s, "257 \"%s\"", path);
    }
}

/* RMD <gid> "<path>": delete a directory and everything inside. */
void cmd_rmd(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    long long gid;

    if (!open_path(s, arg[0], arg[1], 1, 1, &gid, path, full)) {
        return;
    }
    if (strcmp(path, "/") == 0) {
        reply_code(s, 543);
    } else if (is_locked(gid, path) || transfer_busy(gid, path)) {
        reply_code(s, 443);
    } else {
        start_job(s, gid, path, "", full, NULL);
    }
}

/* DELE <gid> "<path>" */
void cmd_dele(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    struct stat info;
    long long gid;

    if (!open_path(s, arg[0], arg[1], 1, 0, &gid, path, full)) {
        return;
    }
    if (lstat(full, &info) != 0) {
        reply_code(s, 514);
    } else if (!S_ISREG(info.st_mode)) {
        reply_code(s, 574);
    } else if (is_locked(gid, path)) {
        reply_code(s, 443);
    } else if (transfer_busy(gid, path)) {
        reply_code(s, 444);
    } else {
        reply_code(s, unlink(full) == 0 ? 250 : 480);
    }
}

/* The last step of RENAME and MOVE. It never overwrites an existing target. */
static void move_entry(struct session *s, long long gid, const char *path, const char *target,
                       const char *full, int is_directory)
{
    char new_full[PATH_MAX];

    real_path(gid, target, new_full);
    if (is_taken(gid, target)) {
        reply_code(s, 523);
    } else if (is_locked(gid, path) || is_locked(gid, target)) {
        reply_code(s, 443);
    } else if (transfer_busy(gid, path)) {
        reply_code(s, is_directory ? 443 : 444);
    } else if (rename(full, new_full) != 0) {
        reply_code(s, errno == ENAMETOOLONG ? 553 : 480);
    } else {
        reply_code(s, 250);
    }
}

/* RENAME <gid> "<path>" "<new_name>" */
void cmd_rename(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char target[PATH_MAX];
    struct stat info;
    long long gid;
    int parent_length;

    if (!is_file_name(arg[2])) {
        reply_code(s, 553);
        return;
    }
    if (!open_path(s, arg[0], arg[1], 1, 0, &gid, path, full)) {
        return;
    }
    if (strcmp(path, "/") == 0) {
        reply_code(s, 543);
        return;
    }
    if (lstat(full, &info) != 0) {
        reply_code(s, 513);
        return;
    }
    parent_length = (int)(strrchr(path, '/') - path);
    if ((size_t)parent_length + strlen(arg[2]) + 2 > PATH_MAX - 64) {
        reply_code(s, 553);
        return;
    }
    memcpy(target, path, (size_t)parent_length);
    sprintf(target + parent_length, "/%s", arg[2]);
    move_entry(s, gid, path, target, full, S_ISDIR(info.st_mode));
}

/**
 * @function open_two_paths: The checks shared by MOVE and COPY, in protocol order.
 *
 * @param arg: <gid> "<source>" "<destination>"
 * @param need_dir: 1 if the destination must be an existing directory (MOVE).
 * @param is_directory: Filled with 1 if the source is a directory, 0 if it is a file.
 *
 * @return: 1 if the caller may continue, 0 if a reply was sent.
 */
static int open_two_paths(struct session *s, char **arg, int need_dir, long long *gid,
                          char *source, char *destination, char *full, int *is_directory)
{
    struct stat info;
    int code;
    int code2;

    if (!normalize(arg[1], source) || !normalize(arg[2], destination)) {
        reply_code(s, 553);
        return 0;
    }
    if (!require_group(s, arg[0], 1, gid)) {
        return 0;
    }
    /* The source is "/", or the destination is the source itself or inside it. */
    if (is_inside(destination, source)) {
        reply_code(s, 543);
        return 0;
    }
    real_path(*gid, source, full);
    code = check_path(*gid, source, 0);
    if (code == 0 && lstat(full, &info) != 0) {
        code = 513;
    }
    code2 = check_path(*gid, destination, need_dir);
    if (code == 0 || (code == 573 && code2 == 513)) {
        code = code2;                            /* 513 comes before 573 in the protocol */
    }
    if (code != 0) {
        reply_code(s, code);
        return 0;
    }
    *is_directory = S_ISDIR(info.st_mode);
    return 1;
}

/* MOVE <gid> "<source>" "<destination_dir>": the name stays the same. */
void cmd_move(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char folder[PATH_MAX];
    char target[PATH_MAX];
    long long gid;
    int is_directory;

    if (!open_two_paths(s, arg, 1, &gid, path, folder, full, &is_directory)) {
        return;
    }
    strcpy(target, strcmp(folder, "/") == 0 ? "" : folder);
    if (!append_name(target, strrchr(path, '/') + 1) || strlen(target) > PATH_MAX - 64) {
        reply_code(s, 553);
        return;
    }
    move_entry(s, gid, path, target, full, is_directory);
}

/* COPY <gid> "<source>" "<destination_path>" */
void cmd_copy(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    char target[PATH_MAX];
    char target_full[PATH_MAX];
    long long gid;
    int is_directory;

    if (!open_two_paths(s, arg, 0, &gid, path, target, full, &is_directory)) {
        return;
    }
    real_path(gid, target, target_full);
    if (is_taken(gid, target)) {
        reply_code(s, 523);
    } else if (is_locked(gid, path) || is_locked(gid, target)) {
        reply_code(s, 443);
    } else {
        start_job(s, gid, path, target, full, target_full);
    }
}

/* ---------------------------------------------------------------- upload and download */

/* STOR <gid> <size> "<path>": reply 150, then receive exactly <size> raw bytes.
 * From 150 on, is_taken() sees this session, so the path is reserved for this upload. */
void cmd_stor(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    struct statvfs disk;
    unsigned long long size = strtoull(arg[1], NULL, 10);
    long long gid;

    if (!open_path(s, arg[0], arg[2], 0, 0, &gid, path, full)) {
        return;
    }
    if (is_taken(gid, path)) {
        reply_code(s, 523);
        return;
    }
    if (is_locked(gid, path)) {
        reply_code(s, 443);
        return;
    }
    /* Is there enough disk space? */
    if (statvfs(STORAGE, &disk) != 0 ||
        size / disk.f_frsize > (unsigned long long)disk.f_bavail) {
        reply_code(s, 480);
        return;
    }
    snprintf(s->temp_path, sizeof(s->temp_path), "%s/XXXXXX", TEMP_DIR);
    s->file_fd = mkstemp(s->temp_path);          /* Every upload has its own temporary file */
    if (s->file_fd < 0) {
        reply_code(s, 480);
        return;
    }
    s->gid = gid;
    snprintf(s->path, sizeof(s->path), "%s", path);
    s->size = size;
    s->remaining = size;
    s->state = RAW_RECV;
    reply(s, "150 Ready to receive %llu bytes", size);
}

/* All bytes are here: give the temporary file its real name without overwriting. */
static void finish_upload(struct session *s)
{
    char full[PATH_MAX];
    int code = 226;

    s->state = AUTHED;
    real_path(s->gid, s->path, full);
    /* link() fails if the target exists, so a file is never overwritten. */
    if (close(s->file_fd) != 0 || link(s->temp_path, full) != 0) {
        code = 480;
    }
    unlink(s->temp_path);
    reply_code(s, code);
}

/**
 * @function receive_step: RAW_RECV. Write the received bytes to the temporary file.
 *
 * @return: 1 when the upload is finished, 0 if more data is needed.
 */
int receive_step(struct session *s)
{
    size_t count = s->in_length < s->remaining ? s->in_length : (size_t)s->remaining;
    size_t written = 0;

    while (written < count) {
        ssize_t result = write(s->file_fd, s->in + written, count - written);

        if (result <= 0) {
            /* The rest of the file is still coming, so the connection must be closed. */
            drop_session(s, 0);
            return 0;
        }
        written += (size_t)result;
    }
    memmove(s->in, s->in + count, s->in_length - count);
    s->in_length -= count;
    s->remaining -= count;
    if (s->remaining > 0) {
        return 0;
    }
    finish_upload(s);
    return 1;
}

/* RETR <gid> "<path>": reply 150 with the size, then send the raw bytes. */
void cmd_retr(struct session *s, char **arg)
{
    char path[PATH_MAX];
    char full[PATH_MAX];
    struct stat info;
    long long gid;

    if (!open_path(s, arg[0], arg[1], 0, 0, &gid, path, full)) {
        return;
    }
    if (lstat(full, &info) != 0) {
        reply_code(s, 514);
        return;
    }
    if (!S_ISREG(info.st_mode)) {
        reply_code(s, 574);
        return;
    }
    if (is_locked(gid, path)) {
        reply_code(s, 443);
        return;
    }
    s->file_fd = open(full, O_RDONLY);
    if (s->file_fd < 0) {
        reply_code(s, 480);
        return;
    }
    if (fstat(s->file_fd, &info) != 0) {         /* Size of the file that is really open */
        close(s->file_fd);
        reply_code(s, 480);
        return;
    }
    s->gid = gid;
    snprintf(s->path, sizeof(s->path), "%s", path);
    s->size = (unsigned long long)info.st_size;
    s->remaining = s->size;
    s->state = RAW_SEND;
    reply(s, "150 Opening data stream for %llu bytes", s->remaining);
}

/* RAW_SEND: queue the next block of the file, or 226 when everything was sent. */
void send_step(struct session *s)
{
    char block[BLOCK_SIZE];
    ssize_t count;

    if (s->remaining == 0) {
        close(s->file_fd);
        s->state = AUTHED;
        reply_code(s, 226);
        return;
    }
    count = read(s->file_fd, block,
                 s->remaining < BLOCK_SIZE ? (size_t)s->remaining : BLOCK_SIZE);
    if (count <= 0 || !text_add(&s->out, block, (size_t)count)) {
        drop_session(s, 0);                      /* No reply inside file bytes */
        return;
    }
    s->remaining -= (unsigned long long)count;
}
