/*
 * FSMP/4.1 file sharing server (progress version)
 *
 * Usage: ./server Port_Number     (example: ./server 5500)
 *
 * The sockets are blocking and the server talks to ONE client at a time; the
 * next client waits in the accept queue. The poll() version is not done yet.
 */
#include "server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_FILE "server.log"

/* One row per command: name, argument types, login needed, handler.
 * Types: u = username, p = password, w = any word, n = number, q = "quoted string". */
static const struct command {
    const char *name;
    const char *types;
    int need_login;
    void (*handler)(struct session *s, char **arg);
} commands[] = {
    /* Accounts */
    {"REG", "up", 0, cmd_reg},
    {"LOGIN", "ww", 0, cmd_login},
    {"PASSWD", "pp", 1, cmd_passwd},
    {"QUIT", "", 0, cmd_quit},
    /* Groups */
    {"MKGRP", "q", 1, cmd_mkgrp},
    {"LSGRP", "", 1, cmd_lsgrp},
    {"MEMBERS", "n", 1, cmd_members},
    {"JOIN", "n", 1, cmd_join},
    {"REQUESTS", "n", 1, cmd_requests},
    {"APPROVE", "nu", 1, cmd_approve},
    {"REJECT", "nu", 1, cmd_reject},
    {"INVITE", "nu", 1, cmd_invite},
    {"INVITATIONS", "", 1, cmd_invitations},
    {"LEAVE", "n", 1, cmd_leave},
    {"KICK", "nu", 1, cmd_kick},
    /* Files */
    {"MKD", "nq", 1, cmd_mkd},
    {"DELE", "nq", 1, cmd_dele},
    {"RENAME", "nqq", 1, cmd_rename},
    {"MOVE", "nqq", 1, cmd_move},
    {"COPY", "nqq", 1, cmd_copy},
    {"STOR", "nnq", 1, cmd_stor},
    {"RETR", "nq", 1, cmd_retr},
};

/* The fixed text of every reply code. 150, 211, 247 and 257 carry data, so they
 * are written with reply() where they happen. */
static const struct {
    int code;
    const char *text;
} texts[] = {
    {220, "Service ready"}, {221, "Goodbye"}, {226, "Transfer complete"},
    {230, "User logged in"}, {231, "Account created"}, {232, "Password changed"},
    {240, "Group operation successful"}, {250, "File operation successful"},
    {260, "Join request recorded"}, {261, "Invitation recorded"},
    {431, "Account temporarily locked"}, {443, "Directory or group busy"},
    {444, "File busy"}, {469, "Server is full"}, {480, "Server error"},
    {499, "Session timeout"}, {500, "Unknown command"}, {501, "Syntax error in arguments"},
    {505, "Line too long"}, {511, "User does not exist"}, {512, "Group does not exist"},
    {514, "Path does not exist"}, {515, "Not a group member"}, {516, "No such request or invitation"},
    {521, "Username already exists"}, {522, "Group name already exists"},
    {523, "Destination already exists"}, {525, "Already a member"},
    {526, "Request or invitation already pending"}, {529, "Account is online elsewhere"},
    {530, "Not logged in"}, {531, "Wrong username or password"}, {535, "Leader permission required"},
    {541, "Account is disabled"}, {543, "Operation not allowed on this path"},
    {545, "Leader role conflict"}, {549, "Already logged in"}, {552, "Invalid group name"},
    {553, "Invalid name or path"}, {562, "Group is full"}, {573, "Not a directory"},
    {574, "Not a regular file"},
};

/**
 * @function send_all: Send a whole buffer; send() may accept only a part of it.
 */
void send_all(struct session *s, const char *data, size_t length)
{
    size_t sent = 0;

    while (sent < length) {
        ssize_t count = send(s->fd, data + sent, length - sent, MSG_NOSIGNAL);

        if (count <= 0) {
            s->quitting = 1;     /* The connection is broken */
            return;
        }
        sent += (size_t)count;
    }
}

/**
 * @function write_log: Append one line to the activity log.
 *
 * Format: [dd/mm/yyyy hh:mm:ss]$IP:Port$Username$Request$Result
 */
void write_log(const struct session *s, const char *result)
{
    char timestamp[32];
    time_t now = time(NULL);
    FILE *file = fopen(LOG_FILE, "a");

    if (file == NULL) {
        return;
    }
    strftime(timestamp, sizeof(timestamp), "%d/%m/%Y %H:%M:%S", localtime(&now));
    fprintf(file, "[%s]$%s$%s$%s$%s\n", timestamp, s->address, s->user, s->request, result);
    fclose(file);
}

/**
 * @function reply: Send one reply line "<CODE> <TEXT>\r\n" and log it.
 */
void reply(struct session *s, const char *format, ...)
{
    char line[MAX_LINE];
    va_list args;

    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    write_log(s, line);
    send_all(s, line, strlen(line));
    send_all(s, "\r\n", 2);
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
    if (type == 'n') {
        if (value[0] == '\0' || strspn(value, "0123456789") != strlen(value)) {
            return 0;
        }
        errno = 0;
        return strtoull(value, NULL, 10) <= LLONG_MAX && errno == 0;
    }
    return value[0] != '\0';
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
 * Order of checks: command name, arguments, login, then the command itself.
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
 * @function read_line: Read one command line that ends with CRLF.
 *
 * TCP is a stream: one recv() may give half a line or several lines. Reading one
 * byte at a time is slow but simple, and it never takes bytes after the line.
 *
 * @return: 1 if "line" is ready, 0 if the client disconnected,
 *          505 if the line is too long, 501 if it contains a NUL byte.
 */
static int read_line(struct session *s, char *line)
{
    size_t length = 0;           /* Bytes of this line, including '\r' */
    char previous = '\0';
    char c;

    while (recv(s->fd, &c, 1, 0) == 1) {
        if (previous == '\r' && c == '\n') {
            if (length + 1 > MAX_LINE) {
                return 505;
            }
            line[length - 1] = '\0';
            return strlen(line) == length - 1 ? 1 : 501;
        }
        if (length < MAX_LINE) {
            line[length] = c;
            length++;
        }
        previous = c;
    }
    return 0;
}

/**
 * @function serve_client: Handle the commands of one client until it leaves.
 */
static void serve_client(struct session *s)
{
    char line[MAX_LINE];
    int result;

    reply_code(s, 220);
    while (!s->quitting && (result = read_line(s, line)) != 0) {
        if (result == 1) {
            handle_line(s, line);
        } else {
            s->request[0] = '\0';
            reply_code(s, result);
        }
    }
    close(s->fd);
}

/**
 * @function open_listener: Create the listening socket.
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
        listen(fd, 128) != 0) {
        perror("Could not start the server");
        exit(EXIT_FAILURE);
    }
    return fd;
}

/**
 * @function client_address: Write "IP:Port" of the client, for the log.
 */
static void client_address(const struct sockaddr_in *address, char *text, size_t capacity)
{
    char ip[INET_ADDRSTRLEN];

    inet_ntop(AF_INET, &address->sin_addr, ip, sizeof(ip));
    snprintf(text, capacity, "%s:%d", ip, ntohs(address->sin_port));
}

int main(int argc, char *argv[])
{
    struct session s;
    struct sockaddr_in address;
    socklen_t length;
    int listen_fd;
    int port;

    if (argc != 2 || (port = atoi(argv[1])) < 1 || port > 65535) {
        fprintf(stderr, "Usage: %s Port_Number\n", argv[0]);
        return EXIT_FAILURE;
    }
    mkdir(STORAGE, 0755);
    load_accounts();
    load_groups();
    listen_fd = open_listener(port);
    printf("Server is listening on port %d\n", port);
    fflush(stdout);

    while (1) {
        memset(&s, 0, sizeof(s));
        length = sizeof(address);
        s.fd = accept(listen_fd, (struct sockaddr *)&address, &length);
        if (s.fd >= 0) {
            client_address(&address, s.address, sizeof(s.address));
            serve_client(&s);
        }
    }
}
