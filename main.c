#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <dirent.h>
#include <termios.h>
#include <sys/ioctl.h>

/* ─── COLORS ────────────────────────────────────────────── */
#define RESET   "\033[0m"
#define RED     "\033[31m"
#define GREEN   "\033[32m"
#define YELLOW  "\033[33m"
#define CYAN    "\033[36m"
#define BOLD    "\033[1m"

/* ─── BUFFER SIZES ──────────────────────────────────────── */
#define LSH_RL_BUFSIZE  1024
#define LSH_TOK_BUFSIZE 64
#define LSH_TOK_DELIM   " \t\r\n\a"

/* ─── HISTORY ───────────────────────────────────────────── */
#define HISTORY_MAX 100

char *history[HISTORY_MAX];
int   history_count = 0;

void history_add(char *line)
{
    if (line == NULL || strlen(line) == 0) return;
    // don't save duplicates in a row
    if (history_count > 0 &&
        strcmp(history[history_count - 1], line) == 0) return;

    if (history_count < HISTORY_MAX) {
        history[history_count++] = strdup(line);
    } else {
        // buffer full — drop oldest, shift everything left
        free(history[0]);
        int i;
        for (i = 0; i < HISTORY_MAX - 1; i++)
            history[i] = history[i + 1];
        history[HISTORY_MAX - 1] = strdup(line);
    }
}


/* ─── FORWARD DECLARATIONS ──────────────────────────────── */
int lsh_launch(char **args);
int lsh_execute(char **args);
int lsh_cd(char **args);
int lsh_pwd(char **args);
int lsh_help(char **args);
int lsh_exit(char **args);
int lsh_history(char **args);
int lsh_num_builtins(void);
void lsh_autocomplete(char *buf, int *pos, int *bufsize);
void lsh_draw_grid(char **matches, int match_count, int selected);

/* ─── BUILTIN TABLES ────────────────────────────────────── */
char *builtin_str[] = { "cd", "pwd", "help", "exit","history" };

int (*builtin_func[])(char **) = {
    &lsh_cd,
    &lsh_pwd,
    &lsh_help,
    &lsh_exit,
&lsh_history
};

int lsh_num_builtins(void)
{
    return sizeof(builtin_str) / sizeof(char *);
}

/* ─── RAW MODE ──────────────────────────────────────────── */
struct termios orig_termios;

void disable_raw_mode(void)
{
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
}

void enable_raw_mode(void)
{
    tcgetattr(STDIN_FILENO, &orig_termios);
    atexit(disable_raw_mode);
    struct termios raw = orig_termios;
    raw.c_lflag &= ~(ECHO | ICANON);
    raw.c_cc[VMIN]  = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
}

/* ─── BANNER ────────────────────────────────────────────── */
void lsh_banner(void)
{
    printf(BOLD CYAN "\n");
    printf("  ███╗   ███╗ █████╗ ██╗  ██╗   ██████╗ ██╗  ██╗\n");
    printf("  ████╗ ████║██╔══██╗██║  ██║  ██╔════╝ ██║  ██║\n");
    printf("  ██╔████╔██║███████║███████║  ╚█████╗  ███████║\n");
    printf("  ██║╚██╔╝██║██╔══██║██╔══██║   ╚═══██╗ ██╔══██║\n");
    printf("  ██║ ╚═╝ ██║██║  ██║██║  ██║  ██████╔╝ ██║  ██║\n");
    printf("  ╚═╝     ╚═╝╚═╝  ╚═╝╚═╝  ╚═╝  ╚═════╝  ╚═╝  ╚═╝\n");
    printf(RESET YELLOW);
    printf("        My Shell. Follow My Rules .\n");
    printf(RESET "\n");
}

/* ─── DRAW GRID ─────────────────────────────────────────── */
void lsh_draw_grid(char **matches, int match_count, int selected)
{
    struct winsize w;
    ioctl(STDOUT_FILENO, TIOCGWINSZ, &w);
    int term_width = w.ws_col;
    int i;

    int col_width = 0;
    for (i = 0; i < match_count; i++) {
        int len = strlen(matches[i]);
        if (len > col_width) col_width = len;
    }
    col_width += 3;

    int cols = term_width / col_width;
    if (cols < 1) cols = 1;

    for (i = 0; i < match_count; i++) {
        if (i == selected)
            printf(BOLD GREEN "%-*s" RESET, col_width, matches[i]);
        else
            printf(CYAN "%-*s" RESET, col_width, matches[i]);
        if ((i + 1) % cols == 0)
            printf("\r\n");
    }
    if (match_count % cols != 0)
        printf("\r\n");
    fflush(stdout);
}

/* ─── AUTOCOMPLETE ──────────────────────────────────────── */
void lsh_autocomplete(char *buf, int *pos, int *bufsize)
{
    char *matches[256];
    int match_count = 0;
    int i;

    /* scan current directory */
    DIR *dir;
    struct dirent *entry;
    char cwd[1024];
    getcwd(cwd, sizeof(cwd));
    dir = opendir(cwd);
    if (dir != NULL) {
        while ((entry = readdir(dir)) != NULL && match_count < 256) {
            if (strncmp(entry->d_name, buf, *pos) == 0) {
                if (strcmp(entry->d_name, ".") == 0 ||
                    strcmp(entry->d_name, "..") == 0) continue;
                matches[match_count++] = strdup(entry->d_name);
            }
        }
        closedir(dir);
    }

    /* scan PATH */
    char *path_env = getenv("PATH");
    if (path_env != NULL) {
        char *path_copy = strdup(path_env);
        char *path_dir  = strtok(path_copy, ":");
        while (path_dir != NULL && match_count < 256) {
            dir = opendir(path_dir);
            if (dir != NULL) {
                while ((entry = readdir(dir)) != NULL && match_count < 256) {
                    if (strncmp(entry->d_name, buf, *pos) == 0) {
                        int dup = 0;
                        for (i = 0; i < match_count; i++) {
                            if (strcmp(matches[i], entry->d_name) == 0) {
                                dup = 1; break;
                            }
                        }
                        if (!dup)
                            matches[match_count++] = strdup(entry->d_name);
                    }
                }
                closedir(dir);
            }
            path_dir = strtok(NULL, ":");
        }
        free(path_copy);
    }

    /* no matches */
    if (match_count == 0) {
        write(STDOUT_FILENO, "\a", 1);
        printf(RED "\r\n  yeah no. never heard of it.\r\n" RESET);
        printf(BOLD GREEN "sht7eeb??" RESET " ➜  ");
        fflush(stdout);
        write(STDOUT_FILENO, buf, *pos);

    /* one match — complete it */
    } else if (match_count == 1) {
        int match_len = strlen(matches[0]);
        for (i = 0; i < *pos; i++)
            write(STDOUT_FILENO, "\b \b", 3);
        write(STDOUT_FILENO, matches[0], match_len);
        strncpy(buf, matches[0], *bufsize - 1);
        *pos = match_len;

    /* multiple matches — grid navigation */

 } else {
        int selected = 0;
        char nav_key;

        /* get current cursor row */
        printf("\033[6n");
        fflush(stdout);
        int row = 1, col = 1;
        char rbuf[32];
        int rlen = 0;
        char rc;
        while (rlen < (int)sizeof(rbuf) - 1) {
            read(STDIN_FILENO, &rc, 1);
            rbuf[rlen++] = rc;
            if (rc == 'R') break;
        }
        rbuf[rlen] = '\0';
        sscanf(rbuf, "\033[%d;%dR", &row, &col);

        printf("\r\n");
        fflush(stdout);
        lsh_draw_grid(matches, match_count, selected);

        while (1) {
            read(STDIN_FILENO, &nav_key, 1);

            if (nav_key == '\033') {
                char seq[2];
                read(STDIN_FILENO, &seq[0], 1);
                read(STDIN_FILENO, &seq[1], 1);

                if (seq[0] == '[') {
                    struct winsize w;
                    ioctl(STDOUT_FILENO, TIOCGWINSZ, &w);
                    int col_width = 0;
                    for (i = 0; i < match_count; i++) {
                        int len = strlen(matches[i]);
                        if (len > col_width) col_width = len;
                    }
                    col_width += 3;
                    int cols = w.ws_col / col_width;
                    if (cols < 1) cols = 1;

                    if (seq[1] == 'C') selected++;
                    else if (seq[1] == 'D') selected--;
                    else if (seq[1] == 'B') selected += cols;
                    else if (seq[1] == 'A') selected -= cols;
                }

                if (selected < 0) selected = 0;
                if (selected >= match_count) selected = match_count - 1;

                /* ── THE FIX: re-query row before every redraw ── */
                printf("\033[6n");
                fflush(stdout);
                rlen = 0;
                while (rlen < (int)sizeof(rbuf) - 1) {
                    read(STDIN_FILENO, &rc, 1);
                    rbuf[rlen++] = rc;
                    if (rc == 'R') break;
                }
                rbuf[rlen] = '\0';
                sscanf(rbuf, "\033[%d;%dR", &row, &col);
                /* ─────────────────────────────────────────────── */

                /* how many rows does the grid occupy? */
                int col_width = 0;
                for (i = 0; i < match_count; i++) {
                    int len = strlen(matches[i]);
                    if (len > col_width) col_width = len;
                }
                col_width += 3;
                struct winsize w2;
                ioctl(STDOUT_FILENO, TIOCGWINSZ, &w2);
                int cols2 = w2.ws_col / col_width;
                if (cols2 < 1) cols2 = 1;
                int grid_rows = (match_count + cols2 - 1) / cols2;

                /* jump to the first row of the grid, clear down, redraw */
                printf("\033[%d;1H\033[J", row - grid_rows);
                fflush(stdout);
                lsh_draw_grid(matches, match_count, selected);

            } else if (nav_key == '\r' || nav_key == '\n') {
                /* clear grid, write selection */
                int col_width = 0;
                for (i = 0; i < match_count; i++) {
                    int len = strlen(matches[i]);
                    if (len > col_width) col_width = len;
                }
                col_width += 3;
                struct winsize w2;
                ioctl(STDOUT_FILENO, TIOCGWINSZ, &w2);
                int cols2 = w2.ws_col / col_width;
                if (cols2 < 1) cols2 = 1;
                int grid_rows = (match_count + cols2 - 1) / cols2;

                printf("\033[%d;1H\033[J", row - grid_rows);
                fflush(stdout);

                int match_len = strlen(matches[selected]);
                for (i = 0; i < *pos; i++)
                    write(STDOUT_FILENO, "\b \b", 3);
                write(STDOUT_FILENO, matches[selected], match_len);
                strncpy(buf, matches[selected], *bufsize - 1);
                *pos = match_len;
                break;

            } else if (nav_key == 27) {
                /* Esc — cancel, restore prompt */
                int col_width = 0;
                for (i = 0; i < match_count; i++) {
                    int len = strlen(matches[i]);
                    if (len > col_width) col_width = len;
                }
                col_width += 3;
                struct winsize w2;
                ioctl(STDOUT_FILENO, TIOCGWINSZ, &w2);
                int cols2 = w2.ws_col / col_width;
                if (cols2 < 1) cols2 = 1;
                int grid_rows = (match_count + cols2 - 1) / cols2;

                printf("\033[%d;1H\033[J", row - grid_rows);
                fflush(stdout);
                write(STDOUT_FILENO, buf, *pos);
                break;
            }
        }
    }

    for (i = 0; i < match_count; i++)
        free(matches[i]);
}




/* ─── READ LINE ─────────────────────────────────────────── */
char *lsh_read_line(void)
{
int bufsize = LSH_RL_BUFSIZE;
    int position = 0;
    char *buffer = malloc(sizeof(char) * bufsize);
    char c;
    int hist_index = history_count;




    if (!buffer) {
        fprintf(stderr, RED "mah_sh: allocation error\n" RESET);
        exit(EXIT_FAILURE);
    }

    enable_raw_mode();

    while (1) {
        read(STDIN_FILENO, &c, 1);

        if (c == '\r' || c == '\n') {
            disable_raw_mode();
            buffer[position] = '\0';
            write(STDOUT_FILENO, "\r\n", 2);
            return buffer;

        } else if (c == 127 || c == '\b') {
            if (position > 0) {
                position--;
                write(STDOUT_FILENO, "\b \b", 3);
            }

        } else if (c == '\t') {
            buffer[position] = '\0';
            lsh_autocomplete(buffer, &position, &bufsize);

} else if (c == '\033') {
            char seq[2];
            read(STDIN_FILENO, &seq[0], 1);
            read(STDIN_FILENO, &seq[1], 1);

            if (seq[0] == '[') {
                if (seq[1] == 'A' || seq[1] == 'B') {
                    int j;
                    for (j = 0; j < position; j++)
                        write(STDOUT_FILENO, "\b \b", 3);

                    if (seq[1] == 'A') {
                        if (hist_index > 0) hist_index--;
                    } else {
                        if (hist_index < history_count) hist_index++;
                    }

                    if (hist_index < history_count) {
                        int len = strlen(history[hist_index]);
                        strncpy(buffer, history[hist_index], bufsize - 1);
                        position = len;
                        write(STDOUT_FILENO, buffer, position);
                    } else {
                        position = 0;
                        buffer[0] = '\0';
                    }
                }
            }

        } else if (c >= 32 && c < 127) {
            buffer[position] = c;
            position++;
            write(STDOUT_FILENO, &c, 1);
        }
        if (position >= bufsize - 1) {
            bufsize += LSH_RL_BUFSIZE;
            buffer = realloc(buffer, bufsize);
            if (!buffer) {
                fprintf(stderr, RED "mah_sh: allocation error\n" RESET);
                exit(EXIT_FAILURE);
            }
        }
    }
}

/* ─── SPLIT LINE ────────────────────────────────────────── */
char **lsh_split_line(char *line)
{
    int bufsize = LSH_TOK_BUFSIZE;
    int position = 0;
    char **tokens = malloc(bufsize * sizeof(char*));
    char *token;

    if (!tokens) {
        fprintf(stderr, RED "mah_sh: allocation error\n" RESET);
        exit(EXIT_FAILURE);
    }

    token = strtok(line, LSH_TOK_DELIM);
    while (token != NULL) {
        tokens[position] = token;
        position++;
        if (position >= bufsize) {
            bufsize += LSH_TOK_BUFSIZE;
            tokens = realloc(tokens, bufsize * sizeof(char*));
            if (!tokens) {
                fprintf(stderr, RED "mah_sh: allocation error\n" RESET);
                exit(EXIT_FAILURE);
            }
        }
        token = strtok(NULL, LSH_TOK_DELIM);
    }
    tokens[position] = NULL;
    return tokens;
}

/* ─── BUILTINS ──────────────────────────────────────────── */

int lsh_history(char **args)
{
    int i;
    if (history_count == 0) {
        printf(YELLOW " bro men sbeeh ma 3malt shy .\n" RESET);
        return 1;
    }
    for (i = 0; i < history_count; i++)
        printf(CYAN "  %3d  " RESET "%s\n", i + 1, history[i]);
    return 1;
}

int lsh_cd(char **args)
{
    if (args[1] == NULL)
        fprintf(stderr, RED "mah_sh: cd WHERE genius?\n" RESET);
    else
        if (chdir(args[1]) != 0)
            perror(RED "mah_sh" RESET);
    return 1;
}

int lsh_pwd(char **args)
{
    char cwd[1024];
    if (getcwd(cwd, sizeof(cwd)) != NULL)
        printf(CYAN "you're sitting in: " BOLD "%s\n" RESET, cwd);
    else
        perror(RED "mah_sh: lost in space\n" RESET);
    return 1;
}

int lsh_help(char **args)
{
    printf(BOLD YELLOW "\n  MAH SH — help? really?\n\n" RESET);
    printf(GREEN "  cd" RESET "      → go somewhere else. or don't.\n");
    printf(GREEN "  pwd" RESET "     → find out where you are. embarrassing.\n");
    printf(GREEN "  help" RESET "    → this. you're welcome.\n");
    printf(GREEN "  exit" RESET "    → finally leaving? took you long enough.\n\n");
    return 1;
}

int lsh_exit(char **args)
{
    printf(YELLOW "  Riii7 Esssed , MAADESH TARJA3 .\n\n" RESET);
    return 0;
}

/* ─── LAUNCH ────────────────────────────────────────────── */
int lsh_launch(char **args)
{
    pid_t pid;
    int status;

    pid = fork();
    if (pid == 0) {
        if (execvp(args[0], args) == -1)
            fprintf(stderr, RED "mah_sh: never heard of '%s'. try again champ.\n" RESET, args[0]);
        exit(EXIT_FAILURE);
    } else if (pid < 0) {
        perror(RED "mah_sh: fork failed, great.\n" RESET);
    } else {
        do {
            waitpid(pid, &status, WUNTRACED);
        } while (!WIFEXITED(status) && !WIFSIGNALED(status));
    }
    return 1;
}

/* ─── EXECUTE ───────────────────────────────────────────── */
int lsh_execute(char **args)
{
    if (args[0] == NULL) {
        printf(YELLOW "mah_sh: say something. anything.\n" RESET);
        return 1;
    }
    int i;
    for (i = 0; i < lsh_num_builtins(); i++) {
        if (strcmp(args[0], builtin_str[i]) == 0)
            return (*builtin_func[i])(args);
    }
    return lsh_launch(args);
}

/* ─── MAIN ──────────────────────────────────────────────── */
int main(int argc, char **argv)
{
    lsh_banner();

    char *line;
    char **args;
    int status = 1;

    do {
        printf(BOLD GREEN "sht7eeb??" RESET " ➜  ");
        fflush(stdout);

        line = lsh_read_line();
if (strcmp(line, "history") != 0)

        history_add(line);
        args = lsh_split_line(line);
        status = lsh_execute(args);
        free(line);
        free(args);
    } while (status);

    return EXIT_SUCCESS;
}
