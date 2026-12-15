/*
 * FSMP/4.1 file sharing client
 *
 * Usage: ./client IP_Addr Port_Number     (example: ./client 127.0.0.1 5500)
 *
 * The client shows a menu. Each choice sends one command, waits for the whole
 * answer, and prints a message chosen by the reply code.
 */
#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define LINE_SIZE 8192
#define BLOCK_SIZE 65536

/* One menu entry. Types: w = plain argument, q = argument sent in "quotes". */
static const struct action {
    const char *label;
    const char *command;
    const char *types;
    const char *prompts[3];
    const char *columns;      /* Header of the list, for the commands that answer 211 */
} actions[] = {
    {"Register", "REG", "ww", {"New username", "New password"}, NULL},
    {"Log in", "LOGIN", "ww", {"Username", "Password"}, NULL},
    {"Change password", "PASSWD", "ww", {"Old password", "New password"}, NULL},
    {"Log out", "QUIT", "", {NULL}, NULL},
    {"Create group", "MKGRP", "q", {"Group name"}, NULL},
    {"List groups", "LSGRP", "", {NULL}, "gid members leader your_role name"},
    {"List members", "MEMBERS", "w", {"Group id"}, "role joined_at username"},
    {"Ask to join a group", "JOIN", "w", {"Group id"}, NULL},
    {"List join requests", "REQUESTS", "w", {"Group id"}, "requested_at username"},
    {"Approve a request", "APPROVE", "ww", {"Group id", "Username"}, NULL},
    {"Reject a request", "REJECT", "ww", {"Group id", "Username"}, NULL},
    {"Invite a user", "INVITE", "ww", {"Group id", "Username"}, NULL},
    {"My invitations", "INVITATIONS", "", {NULL}, "gid invited_by invited_at name"},
    {"Accept an invitation", "ACCEPTINV", "w", {"Group id"}, NULL},
    {"Reject an invitation", "REJECTINV", "w", {"Group id"}, NULL},
    {"Leave a group", "LEAVE", "w", {"Group id"}, NULL},
    {"Remove a member", "KICK", "ww", {"Group id", "Username"}, NULL},
    {"Transfer leadership", "TRANSFERLEAD", "ww", {"Group id", "New leader"}, NULL},
    {"List a folder", "LIST", "wq", {"Group id", "Folder (/ = root)"}, "type size mtime name"},
    {"Create a folder", "MKD", "wq", {"Group id", "New folder path"}, NULL},
    {"Delete a folder", "RMD", "wq", {"Group id", "Folder path"}, NULL},
    {"Delete a file", "DELE", "wq", {"Group id", "File path"}, NULL},
    {"Rename", "RENAME", "wqq", {"Group id", "Path", "New name"}, NULL},
    {"Move", "MOVE", "wqq", {"Group id", "Source path", "Destination folder"}, NULL},
    {"Copy", "COPY", "wqq", {"Group id", "Source path", "Destination path"}, NULL},
    {"Upload a file", "STOR", "", {NULL}, NULL},
    {"Download a file", "RETR", "", {NULL}, NULL},
};

#define ACTION_COUNT ((int)(sizeof(actions) / sizeof(actions[0])))

static const struct {
    int code;
    const char *message;
} messages[] = {
    {150, "Transfer is starting."}, {220, "Connected to the server."}, {221, "Logged out. Goodbye!"},
    {226, "Transfer complete."}, {230, "Login successful."}, {231, "Account created."},
    {232, "Password changed."}, {240, "Done."}, {247, "Group created (the number is its id)."},
    {250, "Done."}, {257, "Folder created."},
    {260, "Your join request is waiting for the leader."}, {261, "Invitation sent."},
    {431, "Too many wrong passwords. The account is locked for 5 minutes."},
    {443, "The folder or group is busy. Try again later."},
    {444, "The file is busy. Try again later."}, {469, "The server is full."},
    {480, "Server error. Try again later."}, {497, "The transfer was interrupted."},
    {499, "Timed out. The server closed the connection."}, {500, "Unknown command."},
    {501, "Wrong or badly formed input."}, {505, "The command is too long."},
    {511, "This user does not exist."}, {512, "This group does not exist."},
    {514, "The file or folder does not exist."}, {515, "Not a member of this group."},
    {516, "There is no such request or invitation."}, {521, "This username is already taken."},
    {522, "This group name is already taken."}, {523, "The destination already exists."},
    {525, "Already a member of this group."}, {526, "A request or invitation is already waiting."},
    {529, "This account is in use on another connection."}, {530, "Please log in first."},
    {531, "Wrong username or password."}, {535, "Only the group leader can do this."},
    {541, "This account is disabled."}, {543, "This is not allowed for this folder."},
    {545, "Not possible for the leader. Transfer the leadership first."},
    {549, "Already logged in."}, {552, "Invalid group name."}, {553, "Invalid name or path."},
    {562, "The group is full."}, {573, "This is not a folder."}, {574, "This is not a file."},
};

static int server_fd;
static char temp_path[1100];    /* Unfinished download, "" if there is none */

/* Runs at exit: an incomplete download must not stay on disk. */
static void remove_temp(void)
{
    if (temp_path[0] != '\0') {
        unlink(temp_path);
        temp_path[0] = '\0';
    }
}

/* The connection cannot be used any more: stop the program. */
static void lost_connection(void)
{
    printf("Lost the connection to the server.\n");
    close(server_fd);
    exit(EXIT_FAILURE);
}

/* send() may send only a part of the data, so repeat until everything is sent. */
static void send_all(const char *data, size_t length)
{
    size_t sent = 0;

    while (sent < length) {
        ssize_t count = send(server_fd, data + sent, length - sent, 0);

        if (count <= 0) {
            /* The server may have said why before closing (for example 499). */
            char reason[128];
            ssize_t read_count = recv(server_fd, reason, sizeof(reason) - 1, MSG_DONTWAIT);

            if (read_count > 0) {
                reason[read_count] = '\0';
                printf("%s", reason);
            }
            lost_connection();
        }
        sent += (size_t)count;
    }
}

/**
 * @function read_line: Read one line, one byte at a time, so that no file data
 *                      after the line is read by mistake.
 */
static void read_line(char *line, size_t capacity)
{
    size_t length = 0;
    char character;

    while (recv(server_fd, &character, 1, 0) == 1) {
        if (character == '\n') {
            line[length] = '\0';
            return;
        }
        if (character != '\r' && length < capacity - 1) {
            line[length++] = character;
        }
    }
    lost_connection();
}

/* Read one reply line, show it, and return its code. */
static int read_reply(char *line, size_t capacity)
{
    size_t i;
    int code;

    read_line(line, capacity);
    code = atoi(line);
    for (i = 0; i < sizeof(messages) / sizeof(messages[0]); i++) {
        if (messages[i].code == code) {
            printf("-> [%s] %s\n", line, messages[i].message);
            break;
        }
    }
    if (i == sizeof(messages) / sizeof(messages[0]) && code != 211) {
        printf("-> %s\n", line);
    }
    if (code == 499 || code == 469) {
        close(server_fd);
        exit(EXIT_FAILURE);
    }
    return code;
}

/* Print a question and read one line typed by the user. */
static void ask(const char *prompt, char *text, size_t capacity)
{
    printf("%s: ", prompt);
    fflush(stdout);
    if (fgets(text, (int)capacity, stdin) == NULL) {
        close(server_fd);
        exit(EXIT_SUCCESS);
    }
    text[strcspn(text, "\r\n")] = '\0';
}

static void send_command(const char *command)
{
    send_all(command, strlen(command));
    send_all("\r\n", 2);
}

/* Every command except STOR and RETR: build the line, send it, show the answer. */
static void run_command(const struct action *action)
{
    char command[LINE_SIZE];
    char input[LINE_SIZE / 4];
    char line[LINE_SIZE];
    size_t length;
    int i;
    int code;

    length = (size_t)snprintf(command, sizeof(command), "%s", action->command);
    for (i = 0; action->types[i] != '\0'; i++) {
        ask(action->prompts[i], input, sizeof(input));
        length += (size_t)snprintf(command + length, sizeof(command) - length,
                                   action->types[i] == 'q' ? " \"%s\"" : " %s", input);
    }
    if (strcmp(action->command, "LEAVE") == 0) {
        ask("If you are the only leader, the group and its files are deleted. Continue? (y/n)",
            input, sizeof(input));
        if (strcmp(input, "y") != 0) {
            return;
        }
    }
    send_command(command);
    code = read_reply(line, sizeof(line));
    if (code == 211) {
        long count = atol(line + 4);        /* "211 <n>": exactly n records follow */

        printf("-> %ld record(s): %s\n", count, action->columns);
        while (count-- > 0) {
            read_line(line, sizeof(line));
            printf("   %s\n", line);
        }
    } else if (code == 221) {
        close(server_fd);
        exit(EXIT_SUCCESS);
    }
}

/* STOR: send the command, wait for 150, send the bytes, wait for 226. */
static void upload(void)
{
    char gid[32];
    char local[1024];
    char remote[2048];
    char line[LINE_SIZE];
    char command[LINE_SIZE];
    char block[BLOCK_SIZE];
    struct stat info;
    unsigned long long remaining;
    int file;

    ask("Group id", gid, sizeof(gid));
    ask("Local file", local, sizeof(local));
    ask("Path on the server (for example /docs/a.bin)", remote, sizeof(remote));
    file = open(local, O_RDONLY);
    if (file < 0 || fstat(file, &info) != 0 || !S_ISREG(info.st_mode)) {
        printf("Cannot open this file.\n");
        if (file >= 0) {
            close(file);
        }
        return;
    }
    remaining = (unsigned long long)info.st_size;
    snprintf(command, sizeof(command), "STOR %s %llu \"%s\"", gid, remaining, remote);
    send_command(command);
    if (read_reply(line, sizeof(line)) == 150) {
        while (remaining > 0) {
            ssize_t count = read(file, block,
                                 remaining < BLOCK_SIZE ? (size_t)remaining : BLOCK_SIZE);

            if (count <= 0) {
                lost_connection();      /* The promised size cannot be sent */
            }
            send_all(block, (size_t)count);
            remaining -= (unsigned long long)count;
        }
        read_reply(line, sizeof(line));
    }
    close(file);
}

/* RETR: save to a temporary file and keep it only after all bytes and 226. */
static void download(void)
{
    char gid[32];
    char remote[2048];
    char local[1024];
    char line[LINE_SIZE];
    char command[LINE_SIZE];
    char block[BLOCK_SIZE];
    unsigned long long remaining;
    int file;
    int code;
    int ok;

    ask("Group id", gid, sizeof(gid));
    ask("Path on the server", remote, sizeof(remote));
    ask("Save as (local file)", local, sizeof(local));
    if (local[0] == '\0' || access(local, F_OK) == 0) {
        printf("Choose a file name that does not exist yet.\n");
        return;
    }
    snprintf(temp_path, sizeof(temp_path), "%s.XXXXXX", local);
    file = mkstemp(temp_path);
    if (file < 0) {
        perror("Cannot create the file");
        temp_path[0] = '\0';
        return;
    }
    snprintf(command, sizeof(command), "RETR %s \"%s\"", gid, remote);
    send_command(command);
    if (read_reply(line, sizeof(line)) != 150 ||
        sscanf(line, "150 Opening data stream for %llu bytes", &remaining) != 1) {
        close(file);
        remove_temp();
        return;
    }
    while (remaining > 0) {
        ssize_t count = recv(server_fd, block,
                             remaining < BLOCK_SIZE ? (size_t)remaining : BLOCK_SIZE, 0);

        if (count <= 0 || write(file, block, (size_t)count) != count) {
            lost_connection();          /* Closing the connection stops the transfer */
        }
        remaining -= (unsigned long long)count;
    }
    code = read_reply(line, sizeof(line));
    ok = fchmod(file, 0644) == 0;
    ok = close(file) == 0 && ok;
    if (code == 226 && ok && rename(temp_path, local) == 0) {
        temp_path[0] = '\0';
        printf("Saved to %s\n", local);
    } else {
        remove_temp();
        printf("The file was not saved.\n");
    }
}

int main(int argc, char *argv[])
{
    struct sockaddr_in server_addr;
    char choice[32];
    char line[LINE_SIZE];
    int port;
    int i;

    if (argc != 3 || (port = atoi(argv[2])) < 1 || port > 65535) {
        fprintf(stderr, "Usage: %s IP_Addr Port_Number\n", argv[0]);
        return EXIT_FAILURE;
    }
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, argv[1], &server_addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid IP address: %s\n", argv[1]);
        return EXIT_FAILURE;
    }
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0 ||
        connect(server_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) != 0) {
        perror("Could not connect to the server");
        return EXIT_FAILURE;
    }
    signal(SIGPIPE, SIG_IGN);       /* A closed connection gives an error, not a crash */
    atexit(remove_temp);
    if (read_reply(line, sizeof(line)) != 220) {
        return EXIT_FAILURE;
    }

    while (1) {
        printf("\n===== MENU =====\n");
        for (i = 0; i < ACTION_COUNT; i++) {
            printf("%2d. %-22s%s", i + 1, actions[i].label, i % 3 == 2 ? "\n" : "");
        }
        printf(" 0. Exit\n");
        ask("Your choice", choice, sizeof(choice));
        i = atoi(choice);
        if (strcmp(choice, "0") == 0) {
            i = 4;                  /* Exit is the same as QUIT */
        }
        if (i < 1 || i > ACTION_COUNT) {
            printf("Invalid choice.\n");
        } else if (strcmp(actions[i - 1].command, "STOR") == 0) {
            upload();
        } else if (strcmp(actions[i - 1].command, "RETR") == 0) {
            download();
        } else {
            run_command(&actions[i - 1]);
        }
    }
}
