/*
 * FSMP/4.2 file sharing server (TCP + non-blocking sockets + poll())
 *
 * Usage: ./server Port_Number     (example: ./server 5500)
 *
 * One process serves all clients. poll() watches every socket. A connection
 * handles one command at a time, in LINE MODE (commands) or RAW MODE (file bytes).
 */
#include "server.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_FILE "server.log"

struct session sessions[MAX_CLIENTS];

/* One row per command: name, argument types, login needed, handler.
 * Types: u = new username, p = new password, w = any word, g = group id, n = file size,
 *        q = "quoted string". */
static const struct command {
    const char *name;
    const char *types;
    int need_login;
    void (*handler)(struct session *s, char **arg);
} commands[] = {
    {"REG", "up", 0, cmd_reg},
    {"LOGIN", "ww", 0, cmd_login},
    {"PASSWD", "wp", 1, cmd_passwd},
    {"QUIT", "", 0, cmd_quit},
    {"MKGRP", "q", 1, cmd_mkgrp},
    {"LSGRP", "", 1, cmd_lsgrp},
    {"MEMBERS", "g", 1, cmd_members},
    {"JOIN", "g", 1, cmd_join},
    {"REQUESTS", "g", 1, cmd_requests},
    {"APPROVE", "gw", 1, cmd_approve},
    {"REJECT", "gw", 1, cmd_reject},
    {"INVITE", "gw", 1, cmd_invite},
    {"INVITATIONS", "", 1, cmd_invitations},
    {"ACCEPTINV", "g", 1, cmd_acceptinv},
    {"REJECTINV", "g", 1, cmd_rejectinv},
    {"LEAVE", "g", 1, cmd_leave},
    {"KICK", "gw", 1, cmd_kick},
    {"TRANSFERLEAD", "gw", 1, cmd_transferlead},
    {"LIST", "gq", 1, cmd_list},
    {"MKD", "gq", 1, cmd_mkd},
    {"RMD", "gq", 1, cmd_rmd},
    {"DELE", "gq", 1, cmd_dele},
    {"RENAME", "gqq", 1, cmd_rename},
    {"MOVE", "gqq", 1, cmd_move},
    {"COPY", "gqq", 1, cmd_copy},
    {"STOR", "gnq", 1, cmd_stor},
    {"RETR", "gq", 1, cmd_retr},
};

/* The fixed text of the reply codes. 150, 211, 247 and 257 carry data, so they are
 * written with reply() where they happen. 469 and 499 are sent just before closing. */
static const struct {
    int code;
    const char *text;
} texts[] = {
    {220, "Service ready"}, {221, "Goodbye"}, {226, "Transfer complete"},
    {230, "User logged in"}, {231, "Account created"}, {232, "Password changed"},
    {240, "Group operation successful"}, {250, "File operation successful"},
    {260, "Join request recorded"}, {261, "Invitation recorded"},
    {431, "Account temporarily locked"}, {443, "Directory or group busy"},
    {444, "File busy"}, {480, "Server error"},
    {500, "Unknown command"}, {501, "Syntax error in arguments"},
    {505, "Line too long"}, {511, "User does not exist"}, {512, "Group does not exist"},
    {513, "Path or directory does not exist"}, {514, "File does not exist"},
    {515, "Not a group member"}, {516, "No such request or invitation"},
    {521, "Username already exists"}, {522, "Group name already exists"},
    {523, "Destination already exists"}, {525, "Already a member"},
    {526, "Request or invitation already pending"}, {529, "Account is online elsewhere"},
    {530, "Not logged in"}, {531, "Wrong username or password"}, {535, "Leader permission required"},
    {543, "Operation not allowed on this path"},
    {545, "Leader role conflict"}, {549, "Already logged in"}, {552, "Invalid group name"},
    {553, "Invalid name or path"}, {562, "Group is full"}, {573, "Not a directory"},
    {574, "Not a regular file"},
};

/**
 * @function text_add: Append bytes to a growing buffer.
 *
 * @return: 1 on success, 0 if there is no memory.
 */
int text_add(struct text *text, const char *data, size_t length)
{
    char *bigger = realloc(text->data, text->length + length + 1);

    if (bigger == NULL) {
        return 0;
    }
    text->data = bigger;
    memcpy(text->data + text->length, data, length);
    text->length += length;
    return 1;
}

/**
 * @function text_printf: Append one formatted piece of text (used for list records).
 *
 * @return: 1 on success, 0 if there is no memory.
 */
int text_printf(struct text *text, const char *format, ...)
{
    char line[MAX_LINE];
    va_list args;
    int length;

    va_start(args, format);
    length = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    return length >= 0 && (size_t)length < sizeof(line) && text_add(text, line, (size_t)length);
}

/**
 * @function write_log: Append one line to the activity log.
 *
 * Format: [dd/mm/yyyy hh:mm:ss]$IP:Port$Username$Request$Result
 *
 * @param user: "" if the client is not logged in (written as "-").
 * @param request: The command line, or the name of an event (EV_...).
 * @param result: The reply code, or "-" for an event without a reply.
 */
void write_log(const char *address, const char *user, const char *request, const char *result)
{
    char timestamp[32];
    time_t now = time(NULL);
    FILE *file = fopen(LOG_FILE, "a");

    if (file == NULL) {
        return;
    }
    strftime(timestamp, sizeof(timestamp), "%d/%m/%Y %H:%M:%S", localtime(&now));
    fprintf(file, "[%s]$%s$%s$%s$%s\n", timestamp, address, user[0] != '\0' ? user : "-",
            request, result);
    fclose(file);
}

/**
 * @function reply: Queue one reply line "<CODE> <TEXT>\r\n", then log the command.
 *
 * Every command has one log line. 150 is not logged, because 226 or 480 will follow.
 */
void reply(struct session *s, const char *format, ...)
{
    char line[MAX_LINE];
    va_list args;

    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    text_add(&s->out, line, strlen(line));
    text_add(&s->out, "\r\n", 2);
    line[3] = '\0';                          /* The log only needs the code */
    if (strcmp(line, "150") != 0) {
        write_log(s->address, s->user, s->request, line);
    }
}

/**
 * @function reply_code: Reply with a code that only has a fixed text.
 */
void reply_code(struct session *s, int code)
{
    size_t i;

    for (i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        if (texts[i].code == code) {
            reply(s, "%d %s", code, texts[i].text);
            return;
        }
    }
}

/**
 * @function reply_list: Send "211 <n>" followed by exactly n record lines.
 *
 * The records are prepared before the header is sent.
 */
void reply_list(struct session *s, int count, const struct text *records)
{
    reply(s, "211 %d", count);
    if (records->length > 0 && !text_add(&s->out, records->data, records->length)) {
        drop_session(s, 0);
    }
}

/**
 * @function drop_session: Close a connection and free its resources.
 *
 * An unfinished upload loses its temporary file. No reply is put inside file bytes:
 * a broken transfer is only written to the log.
 *
 * @param timeout: 1 if the client was silent for too long, 0 for any other reason.
 */
void drop_session(struct session *s, int timeout)
{
    char event[MAX_LINE];
    unsigned long long done = s->size - s->remaining;

    if (s->state == CLOSED) {
        return;
    }
    if (s->state == RAW_RECV || s->state == RAW_SEND) {
        if (s->state == RAW_SEND && done > 0) {
            done -= s->out.length - s->out_sent;   /* Read from the file but not sent yet */
        }
        snprintf(event, sizeof(event), "%s %lld \"%s\" %llu/%llu bytes",
                 timeout ? "EV_TRANSFER_TIMEOUT" : "EV_TRANSFER_ABORTED",
                 s->gid, s->path, done, s->size);
        write_log(s->address, s->user, event, "-");
    } else if (timeout) {
        write_log(s->address, s->user, "EV_IDLE_TIMEOUT", "499");
    } else {
        write_log(s->address, s->user, "EV_DISCONNECT", "-");
    }
    if (s->state == RAW_RECV || s->state == RAW_SEND) {
        close(s->file_fd);
        if (s->state == RAW_RECV) {
            unlink(s->temp_path);
        }
    }
    close(s->fd);
    free(s->out.data);
    s->out.data = NULL;
    s->out.length = 0;
    s->state = CLOSED;
}

/**
 * @function flush_output: Send as much of the output queue as the socket accepts.
 *
 * @return: 1 if the connection is fine, 0 if it is broken.
 */
static int flush_output(struct session *s)
{
    while (s->out_sent < s->out.length) {
        ssize_t count = send(s->fd, s->out.data + s->out_sent, s->out.length - s->out_sent,
                             MSG_NOSIGNAL);

        if (count < 0) {
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        }
        s->out_sent += (size_t)count;
        if (s->state == RAW_SEND) {
            s->last_active = time(NULL);
        }
    }
    free(s->out.data);
    s->out.data = NULL;
    s->out.length = 0;
    s->out_sent = 0;
    return 1;
}

/**
 * @function valid_argument: Check an unquoted argument against its type.
 */
static int valid_argument(char type, const char *value)
{
    if (type == 'u') {
        return is_username(value);
    }
    if (type == 'p') {
        return is_password(value);
    }
    if (type == 'g' || type == 'n') {
        if (value[0] == '\0' || strspn(value, "0123456789") != strlen(value)) {
            return 0;
        }
        /* No leading zero. Only a file size may be "0". */
        if (value[0] == '0' && (type == 'g' || value[1] != '\0')) {
            return 0;
        }
        errno = 0;
        return strtoull(value, NULL, 10) <= LLONG_MAX && errno == 0;
    }
    return value[0] != '\0' && strpbrk(value, "\r\n") == NULL;
}

/**
 * @function parse_arguments: Cut the arguments of a command in place.
 *
 * @param p: The text after the command name, or NULL if there is none.
 * @param types: The expected argument types.
 * @param arg: Receives the arguments (quotes removed).
 *
 * @return: 1 if the number and the form of the arguments are correct.
 */
static int parse_arguments(char *p, const char *types, char **arg)
{
    for (; *types != '\0'; types++, arg++) {
        if (p == NULL) {
            return 0;
        }
        if (*types == 'q') {
            if (*p != '"') {
                return 0;
            }
            *arg = ++p;
            p = strchr(p, '"');
            if (p == NULL) {
                return 0;
            }
            *p++ = '\0';
            if (*p == ' ') {
                p++;
            } else if (*p == '\0') {
                p = NULL;
            } else {
                return 0;
            }
        } else {
            *arg = p;
            p = strchr(p, ' ');
            if (p != NULL) {
                *p++ = '\0';
            }
            if (!valid_argument(*types, *arg)) {
                return 0;
            }
        }
    }
    return p == NULL;
}

/**
 * @function remember_request: Keep the command for the log, without passwords.
 */
static void remember_request(struct session *s, const char *line)
{
    char *p;

    if (strncmp(line, "LOGIN ", 6) == 0 || strncmp(line, "REG ", 4) == 0) {
        const char *space = strchr(strchr(line, ' ') + 1, ' ');
        int keep = space != NULL ? (int)(space - line) : (int)strlen(line);

        snprintf(s->request, sizeof(s->request), "%.*s ***", keep, line);
    } else if (strncmp(line, "PASSWD ", 7) == 0) {
        snprintf(s->request, sizeof(s->request), "PASSWD *** ***");
    } else {
        snprintf(s->request, sizeof(s->request), "%s", line);
    }
    for (p = s->request; *p != '\0'; p++) {
        if ((unsigned char)*p < 32) {
            *p = '?';   /* A request must stay on one log line */
        }
    }
}

/**
 * @function handle_line: Process one command line (without CRLF).
 *
 * Order of checks: command name, arguments, login, then the command itself
 * checks names and paths, group and role, and finally the resources.
 */
static void handle_line(struct session *s, char *line)
{
    char *arg[3] = {NULL, NULL, NULL};
    char *rest;
    size_t i;

    remember_request(s, line);
    rest = strchr(line, ' ');
    if (rest != NULL) {
        *rest++ = '\0';
    }
    for (i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(line, commands[i].name) != 0) {
            continue;
        }
        if (!parse_arguments(rest, commands[i].types, arg)) {
            reply_code(s, 501);
        } else if (commands[i].need_login && s->state == NOT_AUTH) {
            reply_code(s, 530);
        } else {
            commands[i].handler(s, arg);
        }
        return;
    }
    reply_code(s, 500);
}

/**
 * @function consume: Remove the first bytes of the input buffer.
 */
static void consume(struct session *s, size_t count)
{
    memmove(s->in, s->in + count, s->in_length - count);
    s->in_length -= count;
}

/**
 * @function next_line: LINE MODE. Take one complete line from the buffer.
 *
 * TCP is a stream: a recv() may give half a line or several lines at once.
 *
 * @return: 1 if something was processed, 0 if more data is needed.
 */
static int next_line(struct session *s)
{
    size_t end = 0;
    size_t length;
    size_t i;
    char line[MAX_LINE];

    while (end + 1 < s->in_length && !(s->in[end] == '\r' && s->in[end + 1] == '\n')) {
        end++;
    }
    if (end + 1 >= s->in_length) {          /* No CRLF yet */
        if (s->discarding || s->in_length >= MAX_LINE) {
            /* Too long: throw the bytes away, but keep a '\r' that may start the CRLF. */
            int keep = s->in_length > 0 && s->in[s->in_length - 1] == '\r';

            consume(s, s->in_length - (size_t)keep);
            s->discarding = 1;
        }
        return 0;
    }

    length = end + 2;
    s->last_active = time(NULL);            /* Only a complete line counts as activity */
    if (s->discarding || length > MAX_LINE) {
        consume(s, length);
        s->discarding = 0;
        strcpy(s->request, "(line too long)");
        reply_code(s, 505);
        return 1;
    }
    memcpy(line, s->in, end);
    line[end] = '\0';
    for (i = 0; i < end; i++) {
        if (line[i] == '\0') {
            line[i] = '\n';                 /* Refuse a NUL byte like a lone CR or LF */
        }
    }
    consume(s, length);
    handle_line(s, line);
    return 1;
}

/**
 * @function serve: Advance one connection as far as possible without blocking.
 *
 * A new command is read only after the previous reply has been sent completely.
 */
void serve(struct session *s)
{
    while (s->state != CLOSED) {
        if (!flush_output(s)) {
            drop_session(s, 0);
        } else if (s->out.length > 0 || s->job != 0) {
            return;                          /* Wait for POLLOUT or for the job */
        } else if (s->quitting) {
            drop_session(s, 0);
        } else if (s->state == RAW_SEND) {
            send_step(s);
            if (s->state == RAW_SEND) {      /* One block per turn, so others get served */
                flush_output(s);
                return;
            }
        } else if (s->state == RAW_RECV) {
            if (!receive_step(s)) {
                return;
            }
        } else if (!next_line(s)) {
            return;
        }
    }
}

/**
 * @function read_socket: Receive the available bytes of one client, then process them.
 */
static void read_socket(struct session *s)
{
    ssize_t count = recv(s->fd, s->in + s->in_length, sizeof(s->in) - s->in_length, 0);

    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        return;
    }
    if (count <= 0) {
        drop_session(s, 0);
        return;
    }
    s->in_length += (size_t)count;
    if (s->state == RAW_RECV) {
        s->last_active = time(NULL);
    }
    serve(s);
}

/**
 * @function accept_client: Accept one connection and greet it with 220 (or 469).
 */
static void accept_client(int listen_fd)
{
    struct sockaddr_in address;
    socklen_t length = sizeof(address);
    char ip[INET_ADDRSTRLEN];
    char client[64];
    int fd = accept(listen_fd, (struct sockaddr *)&address, &length);
    int i;

    if (fd < 0) {
        return;
    }
    inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
    snprintf(client, sizeof(client), "%s:%d", ip, ntohs(address.sin_port));
    for (i = 0; i < MAX_CLIENTS && sessions[i].state != CLOSED; i++) {
    }
    if (i == MAX_CLIENTS) {
        send(fd, "469 Too many connections\r\n", 26, MSG_NOSIGNAL);
        write_log(client, "", "EV_CONNECTION_LIMIT", "469");
        close(fd);
        return;
    }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    memset(&sessions[i], 0, sizeof(sessions[i]));
    sessions[i].fd = fd;
    sessions[i].state = NOT_AUTH;
    sessions[i].last_active = time(NULL);
    strcpy(sessions[i].address, client);
    strcpy(sessions[i].request, "EV_CONNECT");
    reply_code(&sessions[i], 220);
    serve(&sessions[i]);
}

/**
 * @function check_timeout: Close a connection that has been silent for too long.
 */
static void check_timeout(struct session *s)
{
    int raw = s->state == RAW_RECV || s->state == RAW_SEND;

    if (time(NULL) - s->last_active < (raw ? TRANSFER_TIMEOUT : IDLE_TIMEOUT)) {
        return;
    }
    if (!raw && s->out.length == 0) {          /* Never put a reply inside file bytes */
        send(s->fd, "499 Session timeout\r\n", 21, MSG_NOSIGNAL);
    }
    drop_session(s, 1);
}

/**
 * @function prepare_storage: Create the storage folders and remove old temporary files.
 */
static void prepare_storage(void)
{
    DIR *dir;
    struct dirent *entry;
    char path[PATH_MAX];

    mkdir(STORAGE, 0755);
    mkdir(TEMP_DIR, 0755);
    dir = opendir(TEMP_DIR);
    if (dir == NULL) {
        perror("Could not open the storage directory");
        exit(EXIT_FAILURE);
    }
    while ((entry = readdir(dir)) != NULL) {
        snprintf(path, sizeof(path), "%s/%s", TEMP_DIR, entry->d_name);
        unlink(path);
    }
    closedir(dir);
}

/**
 * @function open_listener: Create the non-blocking listening socket.
 */
static int open_listener(int port)
{
    struct sockaddr_in address;
    int option = 1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons((uint16_t)port);
    if (fd < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &option, sizeof(option)) != 0 ||
        bind(fd, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(fd, 128) != 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        perror("Could not start the server");
        exit(EXIT_FAILURE);
    }
    return fd;
}

int main(int argc, char *argv[])
{
    struct pollfd fds[MAX_CLIENTS + 1];   /* fds[i + 1] belongs to sessions[i] */
    int listen_fd;
    int port;
    int i;

    if (argc != 2 || (port = atoi(argv[1])) < 1 || port > 65535) {
        fprintf(stderr, "Usage: %s Port_Number\n", argv[0]);
        return EXIT_FAILURE;
    }
    signal(SIGPIPE, SIG_IGN);
    prepare_storage();
    load_accounts();
    load_groups();
    listen_fd = open_listener(port);
    printf("Server is listening on port %d\n", port);
    fflush(stdout);

    while (1) {
        fds[0].fd = listen_fd;
        fds[0].events = POLLIN;
        for (i = 0; i < MAX_CLIENTS; i++) {
            struct session *s = &sessions[i];

            /* poll() ignores a negative fd: unused slots and sessions waiting for a job. */
            fds[i + 1].fd = (s->state == CLOSED || s->job != 0) ? -1 : s->fd;
            fds[i + 1].events = (s->out.length > 0 || s->state == RAW_SEND) ? POLLOUT : POLLIN;
        }
        /* Wake up regularly to check timeouts and finished jobs. */
        if (poll(fds, MAX_CLIENTS + 1, 100) < 0) {
            continue;
        }
        for (i = 0; i < MAX_CLIENTS; i++) {
            struct session *s = &sessions[i];

            if (s->state == CLOSED) {
                continue;
            }
            if (s->job != 0) {
                check_job(s);
                continue;
            }
            if (fds[i + 1].revents != 0) {
                if (fds[i + 1].events == POLLIN) {
                    read_socket(s);
                } else {
                    serve(s);
                }
            }
            if (s->state != CLOSED && s->job == 0) {
                check_timeout(s);
            }
        }
        if (fds[0].revents & POLLIN) {
            accept_client(listen_fd);
        }
    }
}
