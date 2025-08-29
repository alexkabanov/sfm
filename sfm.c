#include <alloca.h>
#include <getopt.h>
#include <signal.h>
#include <stddef.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <fcntl.h>
#include <sys/types.h>
#include <poll.h>
#include <sys/signalfd.h>
#include <libgen.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <dirent.h>
#include <unistd.h>
#include <fnmatch.h>
#include <regex.h>
#include <ctype.h>
#include <time.h>

#define MSG_MAX 255
#define MODE_SELECT_DIR   0b001
#define MODE_SELECT_FILE  0b010
#define MODE_MULTI_SELECT 0b100

typedef enum { KEY_NONE, KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7,
               KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12, KEY_INSERT, KEY_DELETE,
               KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN, KEY_ARROW_UP, KEY_ARROW_DOWN,
               KEY_ARROW_LEFT, KEY_ARROW_RIGHT, KEY_MOUSE_LEFT, KEY_MOUSE_RIGHT,
               KEY_MOUSE_MIDDLE, KEY_MOUSE_RELEASE, KEY_MOUSE_WHEEL_UP, KEY_MOUSE_WHEEL_DOWN,
             } Key;

typedef enum { CUT, COPY, PASTE } Clip;

struct Node
{
    char *name;
    struct stat stat;
    bool filtered;
    struct Node *next;
};

struct LsColor
{
    const char *mask;
    const char *fmt;
    struct LsColor *next;
};

struct NodeStateItem
{
    char *path;
    char *cur;
    char sort;
    struct NodeStateItem *next;
};

char cwd[PATH_MAX];
static bool term = false;
static struct termios tios;
static struct termios orig_tios;
static struct winsize sz;
static char msg[MSG_MAX];
static bool hidden = false;
static struct Node *nodes = NULL;
static int nodes_num = 0;
static regex_t regex;
static bool filter = false;
static int *filtered = NULL;
static int filtered_num = 0;
static int scroll = 0;
static int cur = 0;
static bool *sel = NULL;
static int nsel = 0;
static char *ls_colors = NULL;
static struct LsColor *colors = NULL;
static int ncolors = 0;
static int sfd = 0; /* signal file descriptor */
static int mode = 0;
static bool detail = false;
static struct NodeStateItem *state = NULL;
static char sort = 'n';

#include "input.inl"

static void reset_term();

void
die ( const char *errstr, ... )
{
    reset_term();
    va_list ap;
    va_start ( ap, errstr );
    vfprintf ( stderr, errstr, ap );
    va_end ( ap );
    fflush ( stderr );
    exit ( 1 );
}

static char *
utf8_prev_char ( const char *p )
{
    while ( true )
        {
            p--;
            if ( (*p & 0xc0 ) != 0x80 )
                return ( char * ) p;
        }
}

static void
print_msg ( const char *format, ... )
{
    va_list args;
    va_start ( args, format );
    vsnprintf ( msg, MSG_MAX, format, args );
    va_end ( args );
    char *nl = strchr ( msg, '\n' );
    if ( nl != NULL )
        *nl = '\0';
}

static inline void
clear_msg()
{
    *msg = '\0';
}

static void
resize()
{
    memset (&sz, 0, sizeof ( struct winsize ) );
    ioctl ( STDIN_FILENO, TIOCGWINSZ, &sz );
}

static void
read_ls_colors()
{
    ls_colors = getenv ( "LS_COLORS" );
    if ( ls_colors == NULL )
        return;
    ls_colors = strdup ( ls_colors );
    struct LsColor *first = NULL, **head = &first;
    char *delim = ": ", *ptr = ls_colors, *item;
    item = strsep (&ptr, delim );
    ncolors = 0;
    while ( ptr != NULL && item != NULL )
        {
            if (*item == '\0' )
                continue;
            char *mask = strsep (&item, "=" );
            if ( mask == NULL || item == NULL )
                continue;
            *head = alloca ( sizeof ( struct LsColor ) );
            (*head )->mask = mask;
            (*head )->fmt = item;
            head = & (*head )->next;
            *head = NULL;
            ncolors ++;
            item = strsep (&ptr, delim );
        }
    if ( ncolors == 0 )
        return;
    colors = malloc ( sizeof ( struct LsColor ) * ncolors );
    for ( int i = 0; i < ncolors; i++ )
        {
            colors[i] = *first;
            first = first->next;
        }
}

static void
setup_term()
{
    tcgetattr ( STDERR_FILENO, &orig_tios );
    memcpy (&tios, &orig_tios, sizeof ( tios ) );
    cfmakeraw (&tios );
    tcsetattr ( STDERR_FILENO, TCSAFLUSH, &tios );
    resize();
    // Setup the terminal for the TUI.
    // '\e[?1049h': Use alternative screen buffer.
    // '\e[?7l':    Disable line wrapping.
    // '\e[?25l':   Hide the cursor.
    // '\e[2J':     Clear the screen.
    // '\e[1;Nr':   Limit scrolling to scrolling area.
    //              Also sets cursor to (0,0).
    fprintf ( stderr, "\e[?1049h\e[?7l\e[?25l\e[2J\e[1;%dr", sz.ws_row );
    term = true;
}

static void
clear()
{
    // Only clear the scrolling window (dir item list).
    // '\e[%sH':    Move cursor to bottom of scroll area.
    // '\e[9999C':  Move cursor to right edge of the terminal.
    // '\e[1J':     Clear screen to top left corner (from cursor up).
    // '\e[2J':     Clear screen fully (if using tmux) (fixes clear issues).
    // '\e[1;%sr':  Clearing the screen resets the scroll region(?). Re-set it.
    //              Also sets cursor to (0,0).
    fprintf ( stderr, "\e[%dH\e[9999C\e[1J\e[1;%dr", sz.ws_row - 2, sz.ws_row );
}

static void
reset_term()
{
    if (!term )
        return;
    // Reset the terminal to a useable state (undo all changes).
    // '\e[?7h':   Re-enable line wrapping.
    // '\e[?25h':  Unhide the cursor.
    // '\e[2J':    Clear the terminal.
    // '\e[;r':    Set the scroll region to its default value.
    //             Also sets cursor to (0,0).
    // '\e[?1049l: Restore main screen buffer.
    fprintf ( stderr, "\e[?7h\e[?25h\e[2J\e[;r\e[?1049l" );
    tcsetattr ( STDIN_FILENO, TCSAFLUSH, &orig_tios );
    fflush ( stdin );
    fflush ( stdout );
    fflush ( stderr );
    term = false;
}

static void
sel_clear()
{
    if ( sel != NULL )
        free ( sel );
    sel = NULL;
    nsel = 0;
}

static bool
sel_file()
{
    const int idx = filtered != NULL ? filtered[cur] : cur;
    if ( strcmp ( nodes[idx].name, ".." ) == 0 )
        return false;
    if ( mode > 0 )
        {
            if (! ( mode & MODE_MULTI_SELECT ) )
                return false;
            bool isdir = S_ISDIR ( nodes[idx].stat.st_mode );
            if ( ( mode & MODE_SELECT_DIR ) && !isdir )
                return false;
            if ( ( mode & MODE_SELECT_FILE ) && isdir )
                return false;
        }
    if ( sel == NULL )
        {
            sel = calloc ( nodes_num, sizeof ( bool ) );
            if ( sel == NULL )
                die ( "Error calloc!\n" );
        }
    sel[idx] = !sel[idx];
    if ( sel[idx] )
        nsel++;
    else
        nsel --;
    if ( nsel == 0 && sel != NULL )
        {
            free ( sel );
            sel = NULL;
        }
    return true;
}

static void
filtered_clear()
{
    if ( filtered != NULL )
        {
            free ( filtered );
            filtered = NULL;
            filtered_num = 0;
        }
    if ( filter )
        regfree (&regex );
    filter = false;
}

static void
nodes_clear()
{
    if ( nodes == NULL )
        return;
    for ( int i = 0; i < nodes_num; i++ )
        free ( nodes[i].name );
    free ( nodes );
    nodes = NULL;
    nodes_num = 0;
    sel_clear();
    filtered_clear();
}

static int
node_cmp ( const void *val1, const void *val2 )
{
    const struct Node *node1 = ( const struct Node * ) val1;
    const struct Node *node2 = ( const struct Node * ) val2;
    bool d1 = S_ISDIR ( node1->stat.st_mode );
    bool d2 = S_ISDIR ( node2->stat.st_mode );
    if ( d1 == d2 )
        {
            switch ( sort )
                {
                case 't':
                    return node1->stat.st_mtim.tv_sec - node2->stat.st_mtim.tv_sec;
                case 'T':
                    return node2->stat.st_mtim.tv_sec - node1->stat.st_mtim.tv_sec;
                case 's':
                    return  node1->stat.st_size > node2->stat.st_size ? 1 : -1;
                case 'S':
                    return  node2->stat.st_size < node1->stat.st_size ? 1 : -1;
                case 'N':
                    return strcasecmp ( node2->name, node1->name );
                case 'n':
                default:
                    return strcasecmp ( node1->name, node2->name );
                }
        }
    else if ( d1 )
        return -1;
    return 1;
}

static struct Node *
filtered_by_idx ( int idx )
{
    return ( filtered != NULL ) ? nodes + filtered[idx] : nodes + idx;
}


static void
read_cwd()
{
    if ( cwd != getcwd ( cwd, PATH_MAX ) )
        *cwd = '\0';
    DIR *dir = opendir ( cwd );
    if ( dir == NULL )
        {
            print_msg ( "error: %s", strerror ( errno ) );
            return;
        }
    nodes_clear();
    struct Node *first = NULL;
    struct Node **head = &first;
    struct dirent *entry;
    nodes_num = 0;
    while ( ( entry = readdir ( dir ) ) != NULL )
        {
            if ( entry->d_name[0] == '.' )
                {
                    if ( entry->d_name[1] == '\0' || ( entry->d_name[1] == '.' && entry->d_name[2] == '\0' ) )
                        continue;
                    else if (!hidden )
                        continue;
                }
            struct Node *new_node = alloca ( sizeof ( struct Node ) );
            if ( new_node == NULL )
                die ( "Error alloca\n" );
            char path[PATH_MAX + 1];
            strcpy ( path, cwd );
            if ( strncmp ( path, "/", PATH_MAX ) != 0 )
                strncat ( path, "/", PATH_MAX );
            strncat ( path, entry->d_name, PATH_MAX );
            new_node->name = strdup ( entry->d_name );
            new_node->filtered = true;
            if ( stat ( path, & new_node->stat ) != 0 )
                if ( lstat ( path, & new_node->stat ) != 0 )
                    print_msg ( "error: %s\n", strerror ( errno ) );
            new_node->next = NULL;
            *head = new_node;
            head = & new_node->next;
            nodes_num++;
        }
    if ( closedir ( dir ) < 0 )
        die ( "Error: %s\n", strerror ( errno ) );
    if ( first == NULL )
        return;
    nodes = malloc ( sizeof ( struct Node ) * nodes_num );
    if ( nodes == NULL )
        die ( "Error malloc\n" );
    for ( int i = 0; first != NULL; i++ )
        {
            nodes[i] = *first;
            nodes[i].next = NULL;
            first = first->next;
        }
    qsort ( nodes, nodes_num, sizeof ( struct Node ), node_cmp );
    if ( cur >= nodes_num )
        cur = nodes_num - 1;
}

static void
filter_apply ( const char *str )
{
    filtered_clear();
    if ( str != NULL )
        {
            int res = regcomp (&regex, str, 0 );
            if ( res != 0 )
                return;
            filter = true;
        }
    if (!filter )
        return;
    int res = regcomp (&regex, str, 0 );
    if ( res != 0 )
        return;
    int count = 0;
    for ( int i = 0; i < nodes_num; i++ )
        {
            struct Node *node = nodes + i;
            int res = regexec (&regex, node->name, 0, NULL, 0 );
            if ( res == 0 )
                {
                    node->filtered = true;
                    count++;
                }
            else if ( res == REG_NOMATCH )
                node->filtered = false;
            else
                {
                    print_msg ( "regex error!" );
                    return;
                }
        }
    if ( count == 0 )
        return;
    filtered_num = count;
    filtered = malloc ( sizeof ( int ) * filtered_num );
    int *ptr = filtered;
    for ( int i = 0; i < nodes_num; i++ )
        if ( nodes[i].filtered )
            * ( ptr++ ) = i;
    cur = 0;
}

static struct NodeStateItem *
node_state_get_cur()
{
    struct NodeStateItem *res = state;
    while ( res != NULL && strcmp ( cwd, res->path ) != 0 )
        res = res->next;
    return res;
}

static void
node_state_push()
{
    if ( nodes == NULL )
        return;
    struct Node *node = filtered_by_idx ( cur );
    struct NodeStateItem *item = node_state_get_cur();
    if ( item != NULL )
        {
            if ( strcmp ( item->cur, node->name ) != 0 )
                {
                    free ( item->cur );
                    item->cur = strdup ( node->name );
                }
            item->sort = sort;
        }
    else
        {
            item = ( struct NodeStateItem * ) malloc ( sizeof ( struct NodeStateItem ) );
            item->path = strdup ( cwd );
            item->cur = strdup ( node->name );
            item->sort = sort;
            item->next = state;
            state = item;
        }
}

static void
node_state_pop()
{
    if ( nodes == NULL )
        return;
    struct NodeStateItem *item = node_state_get_cur();
    if ( item == NULL )
        return;
    sort = item->sort;
    if ( filtered != NULL )
        {
            for ( int i = 0; i < filtered_num; i++ )
                {
                    struct Node *node = filtered_by_idx ( i );
                    if ( strcmp ( node->name, item->cur ) == 0 )
                        cur = i;
                }
        }
    else
        {
            for ( int i = 0; i < nodes_num; i++ )
                {
                    if ( strcmp ( nodes[i].name, item->cur ) == 0 )
                        cur = i;
                }
        }
}

static void
free_node_state()
{
    while ( state != NULL )
        {
            struct NodeStateItem *del = state;
            state = state->next;
            free ( del->path );
            free ( del->cur );
            free ( del );
        }
}


static void
reprint_status()
{
    // Status_line to print when files are marked for operation.
    // '\e7':       Save cursor position.
    //              This is more widely supported than '\e[s'.
    // '\e[%sH':    Move cursor to bottom of the terminal.
    // '\e[30;41m': Set foreground and background colors.
    // '%*s':       Insert enough spaces to fill the screen width.
    //              This sets the background color to the whole line
    //              and fixes issues in 'screen' where '\e[K' doesn't work.
    // '\r':        Move cursor back to column 0 (was at EOL due to above).
    // '\e[m':      Reset text formatting.
    // '\e[H\e[K':  Clear line below status_line.
    // '\e8':       Restore cursor position.
    //              This is more widely supported than '\e[u'.
    fprintf ( stderr, "\e7\e[%dH\e[37;44m%*s\r(%d/%d) %c %s\e[m\e8",
              sz.ws_row - 1,
              sz.ws_col, "",
              cur + 1, nodes_num,
              sort,
              cwd );
}

static void
reprint_msg()
{
    // Status_line to print when files are marked for operation.
    // '\e[%sH':    Move cursor to bottom of the terminal.
    // '\e[K':      Clear line.
    // '\e[m':      Reset text formatting.
    fprintf ( stderr, "\e[%dH\e[K\e[m%s",
              sz.ws_row, msg );
}

static void
reprint()
{
    clear();
    if ( cur < scroll )
        scroll = cur;
    if ( cur >= scroll + sz.ws_row - 3 )
        scroll = cur - ( sz.ws_row - 3 );
    int last = scroll + sz.ws_row - 3;
    if ( nodes != NULL )
        {
            int visible_num = filtered != NULL ? filtered_num : nodes_num;
            for ( int i = scroll; i < visible_num && i <= last; i++ )
                {
                    struct Node *node = filtered_by_idx ( i );
                    int st_mode = node->stat.st_mode;
                    const char *fmt = "30";
                    // format
                    if ( sel != NULL && sel[i] )
                        fmt = ( i == cur ) ? "1;31;7" : "1;31";
                    else if ( i == cur )
                        fmt = "1;34;7";
                    else if ( S_ISDIR ( st_mode ) )
                        fmt = "34;01";
                    else if ( S_ISBLK ( st_mode ) ) // block
                        fmt = "33;01";
                    else if ( S_ISCHR ( st_mode ) ) // char
                        fmt = "33;01";
                    else if ( ( st_mode & ( S_IXUSR | S_IXGRP | S_IXOTH ) ) ) // executable
                        fmt = "32;01";
                    else if ( S_ISLNK ( st_mode ) ) // link
                        fmt = "31;01";
                    else if ( S_ISSOCK ( st_mode ) || S_ISFIFO ( st_mode ) ) //socket
                        fmt = "35;01";
                    else
                        for ( int j = 0; j < ncolors; j++ )
                            if ( fnmatch ( colors[j].mask, node->name, 0 ) == 0 )
                                fmt = colors[j].fmt;
                    // suffix
                    char *suf = "";
                    if ( sel != NULL && sel[i] )
                        suf = "*";
                    else if ( S_ISDIR ( st_mode ) )
                        suf = "/";
                    if ( detail )
                        {
                            struct tm *tm = localtime (&node->stat.st_mtim.tv_sec );
                            if ( tm == NULL )
                                die ( "Error get localtime\n" );
                            char tstr[64];
                            strftime ( tstr, sizeof ( tstr ), "%Y-%m-%d %H:%M", tm );
                            double size = ( double ) node->stat.st_size;
                            char *un = "BKMGT";
                            while ( size >= 1000 && *un != '\0' )
                                {
                                    size /= 1000;
                                    un++;
                                }
                            char *sfmt = ( size < 10 ) ? "%6.2f%c" : ( size < 100 ) ? "%6.1f%c" : "%6.0f%c";
                            fprintf ( stderr, "\r\e[%sm \e[m%s", fmt, tstr );
                            fprintf ( stderr, sfmt, size, *un );
                            fprintf ( stderr, "  \e[%sm%s%s\e[m\r\n", fmt, node->name, suf );
                        }
                    else
                        fprintf ( stderr, "\r\e[%sm%s%s\e[m\r\n", fmt, node->name, suf );
                }
        }
    else
        fprintf ( stderr, "\rempty" );
    reprint_status();
    reprint_msg();
    fflush ( stdout );
    fflush ( stderr );
}

static char
askchr ( const char *chars, const char *format, ... )
{
    va_list args;
    va_start ( args, format );
    vsnprintf ( msg, MSG_MAX, format, args );
    va_end ( args );
    char *nl = strchr ( msg, '\n' );
    if ( nl != NULL )
        *nl = '\0';
    reprint_msg();
    char b;
    while ( strchr ( chars, ( b = getchar() ) ) == NULL ) ;
    clear_msg();
    reprint_msg();
    return b;
}

static bool
askstr ( char *str, int max, const char *format, ... )
{
    va_list args;
    va_start ( args, format );
    vsnprintf ( msg, MSG_MAX, format, args );
    va_end ( args );
    char *nl = strchr ( msg, '\n' );
    if ( nl != NULL )
        *nl = '\0';
    reprint_msg();
    fprintf ( stderr, "\e[?25h" );
    fflush ( stderr );
    char buf[1024], chr, *cur = str, *endstr = str + max - 1;
    bool res = false;
    while ( true )
        {
            int r = read ( STDIN_FILENO, buf, sizeof ( buf ) - 1 );
            if ( r < 0 )
                die ( "Error: %s\n", strerror ( errno ) );
            buf[r] = '\0';
            const char *ptr = buf, *end = buf + r;
            while ( ptr < end )
                {
                    Key key;
                    ptr = read_input (&key, &chr, ptr );
                    if ( key == KEY_NONE )
                        {
                            // escape
                            if ( chr == '\e' )
                                goto end;
                            // enter
                            if ( chr == '\r' )
                                {
                                    res = true;
                                    goto end;
                                }
                            // backspace
                            if ( ( chr == '\b' || chr == '\x7f' ) && cur > str )
                                {
                                    cur = utf8_prev_char ( cur );
                                    if ( cur <= str )
                                        cur = str;
                                    *cur = '\0';
                                    fprintf ( stderr, "\e[D\e[K" );
                                }
                            else if ( cur < endstr && ( isprint ( chr ) || ( unsigned char ) chr > 0x7F ) )
                                {
                                    *cur++ = chr;
                                    *cur = '\0';
                                    fputc ( chr, stderr );
                                }
                        }
                }
            fflush ( stderr );
        }
end:
    clear_msg();
    reprint_msg();
    fprintf ( stderr, "\e[?25l" );
    fflush ( stderr );
    return res;
}

static void
search()
{
    msg[0] = '/';
    msg[1] = '\0';
    reprint_msg();
    fprintf ( stderr, "\e[?25h" );
    fflush ( stderr );
    char buf[1024], chr, *in = msg + 1, *cur = in, *endin = in + MSG_MAX - 2;
    while ( true )
        {
            int r = read ( STDIN_FILENO, buf, sizeof ( buf ) - 1 );
            if ( r < 0 )
                die ( "Error: %s\n", strerror ( errno ) );
            buf[r] = '\0';
            const char *ptr = buf, *end = buf + r;
            while ( ptr < end )
                {
                    Key key;
                    ptr = read_input (&key, &chr, ptr );
                    if ( key == KEY_NONE )
                        {
                            // escape
                            if ( chr == '\e' )
                                {
                                    filtered_clear();
                                    goto exit;
                                }
                            // enter
                            if ( chr == '\r' )
                                goto exit;
                            // backspace
                            if ( ( chr == '\b' || chr == '\x7f' ) && cur > in )
                                {
                                    cur = utf8_prev_char ( cur );
                                    if ( cur <= in )
                                        cur = in;
                                    *cur = '\0';
                                    fprintf ( stderr, "\e[D\e[K" );
                                }
                            else if ( cur < endin && ( isprint ( chr ) || ( unsigned char ) chr > 0x7F ) )
                                {
                                    *cur++ = chr;
                                    *cur = '\0';
                                    fputc ( chr, stderr );
                                }
                        }
                    if ( key == KEY_ARROW_UP || key == KEY_ARROW_DOWN ||
                         key == KEY_ARROW_RIGHT || key == KEY_ARROW_LEFT )
                        goto exit;
                }
            filter_apply ( in );
            reprint();
            reprint_status();
            fflush ( stderr );
        }
exit:
    clear_msg();
    fprintf ( stderr, "\e[?25l" );
    fflush ( stderr );
}

static void
cd_up()
{
    clear_msg();
    node_state_push();
    char *end = strrchr ( cwd, '/' );
    char from[PATH_MAX + 1] = "";
    if ( end == NULL )
        return;
    if ( end == cwd )
        {
            if ( cwd[1] != '\0' )
                {
                    strncpy ( from, cwd + 1, PATH_MAX );
                    cwd[1] = '\0';
                }
            else
                return;
        }
    else
        {
            *end = '\0';
            strncpy ( from, end + 1, PATH_MAX );
        }
    if ( chdir ( cwd ) != 0 )
        print_msg ( "%s",  strerror ( errno ) );
    read_cwd();
    // move cursor
    node_state_pop();
    for ( int i = 0; i < nodes_num; i++ )
        if ( strcmp ( nodes[i].name, from ) == 0 )
            {
                cur = i;
                break;
            }
    reprint();
}

static void
spawn ( char *const argv[] )
{
    reset_term();
    pid_t pid = fork();
    if ( pid == -1 )
        die ( "Error: %s\n", strerror ( errno ) );
    if ( pid == 0 )
        {
            execvp ( argv[0], argv );
            exit ( EXIT_SUCCESS );
        }
    int ws;
    while ( waitpid ( pid, &ws, 0 ) == -1 && errno == EINTR )
        continue;
    setup_term();
}

static void
node_open()
{
    clear_msg();
    if ( nodes == NULL )
        return;
    node_state_push();
    struct Node *node = filtered_by_idx ( cur );
    if ( S_ISDIR ( node->stat.st_mode ) )
        {
            if ( cwd[1] != '\0' )
                strncat ( cwd, "/", PATH_MAX - 1 );
            strncat ( cwd, node->name, PATH_MAX - 1 );
            if ( chdir ( cwd ) != 0 )
                print_msg ( "%s",  strerror ( errno ) );
            read_cwd();
        }
    else
        {
            char *const cmd[] = {"xdg-open", node->name, NULL};
            spawn ( cmd );
        }
    node_state_pop();
    reprint();
}

static void
node_remove()
{
    clear_msg();
    if ( askchr ( "yn", "Remove %d item%s? [y/n]",
                  ( sel != NULL ) ? nsel : 1, ( nsel > 1 ) ? "s" : "" ) != 'y' )
        return;
    if ( sel != NULL )
        {
            // remove selected
            char **args = alloca ( sizeof ( char * ) * ( nsel + 4 ) );
            char **ptr = args;
            * ( ptr++ ) = "rm";
            * ( ptr++ ) = "-rf";
            * ( ptr++ ) = "--";
            for ( int i = 0; i < nodes_num; i++ )
                {
                    if ( sel[i] )
                        * ( ptr++ ) = nodes[i].name;
                }
            * ( ptr++ ) = NULL;
            spawn ( args );
        }
    else if ( nodes != NULL )
        {
            // remove under cursor
            struct Node *node = filtered_by_idx ( cur );
            char *const rmcmd[] = {"rm", "-rf", "--", node->name, NULL};
            spawn ( rmcmd );
        }
    read_cwd();
    reprint();
}

static void
node_clip ( const Clip clip )
{
    clear_msg();
    int cnt = 0;
    if ( clip == CUT || clip == COPY )
        {
            char *actopt = ( clip == CUT ) ? "-y" : "-c";
            if ( sel != NULL )
                {
                    // selected
                    char **args = alloca ( sizeof ( char * ) * ( nsel + 3 ) );
                    char **ptr = args;
                    * ( ptr++ ) = "xfsel";
                    * ( ptr++ ) = actopt;
                    for ( int i = 0; i < nodes_num; i++ )
                        if ( sel[i] )
                            * ( ptr++ ) = nodes[i].name;
                    * ( ptr++ ) = NULL;
                    spawn ( args );
                    cnt = ptr - args - 3;
                }
            else if ( nodes != NULL )
                {
                    // under cursor
                    struct Node *node = filtered_by_idx ( cur );
                    char *const rmcmd[] = {"xfsel", actopt, node->name, NULL};
                    spawn ( rmcmd );
                    if ( clip == CUT )
                        print_msg ( "Сut 1 file" );
                    else
                        print_msg ( "Copied 1 file" );
                    cnt = 1;
                }
        }
    else if ( clip == PASTE )
        {
            char *const rmcmd[] = {"xfsel", "-p", NULL};
            spawn ( rmcmd );
        }
    read_cwd();
    if ( cnt > 0 )
        print_msg ( "%s %d files", ( clip == CUT ) ? "Cut" : "Copied", cnt );
    reprint();
}

static void
node_rename()
{
    clear_msg();
    if ( sel != NULL )
        {
            // selected
            char **args = alloca ( sizeof ( char * ) * ( nsel + 2 ) );
            char **ptr = args;
            * ( ptr++ ) = "massren";
            for ( int i = 0; i < nodes_num; i++ )
                if ( sel[i] )
                    * ( ptr++ ) = nodes[i].name;
            * ( ptr++ ) = NULL;
            spawn ( args );
        }
    else if ( nodes != NULL )
        {
            // under cursor
            struct Node *node = filtered_by_idx ( cur );
            char *const rmcmd[] = {"massren", node->name, NULL};
            spawn ( rmcmd );
        }
    read_cwd();
    reprint();
}

static void
node_sort()
{
    clear_msg();
    sel_clear();
    sort = askchr ( "unNsStT", "Sort. name [nN], size [sS], time [tT]:" );
    node_state_push();
    read_cwd();
    node_state_pop();
    reprint();
}

static void
node_actions()
{
    clear_msg();
    if ( sel != NULL )
        {
            // remove selected
            char **args = alloca ( sizeof ( char * ) * ( nsel + 2 ) );
            char **ptr = args;
            * ( ptr++ ) = "fa";
            for ( int i = 0; i < nodes_num; i++ )
                {
                    if ( sel[i] )
                        * ( ptr++ ) = nodes[i].name;
                }
            * ( ptr++ ) = NULL;
            spawn ( args );
        }
    else if ( nodes != NULL )
        {
            // remove under cursor
            struct Node *node = filtered_by_idx ( cur );
            char *const rmcmd[] = {"fa", node->name, NULL};
            spawn ( rmcmd );
        }
    read_cwd();
    reprint();
}

static bool
is_selected()
{
    if ( nodes == NULL )
        return false;
    const char *fmt = ( cwd[1] == '\0' ) ? "Select \"%s%s\" (y/n): " : "Select \"%s/%s\" (y/n): ";
    if ( sel != NULL )
        {
            if ( nsel == 1 )
                for ( int i = 0; i < nodes_num; i++ )
                    if ( sel[i] )
                        return askchr ( "yn", fmt, cwd, nodes[i].name ) == 'y';
            return askchr ( "yn", "Select %d items (y/n): ", nsel ) == 'y';
        }
    struct Node *node = filtered_by_idx ( cur );
    const bool isdir = S_ISDIR ( node->stat.st_mode );
    if ( mode & MODE_SELECT_DIR && isdir )
        return askchr ( "yn", fmt, cwd, node->name ) == 'y';
    if ( mode & MODE_SELECT_FILE && !isdir )
        return askchr ( "yn", fmt, cwd, node->name ) == 'y';
    return false;
}

static void
print_sel ()
{
    const char *fmt = ( cwd[1] ) == '\0' ? "%s%s\n" : "%s/%s\n";
    if ( sel != NULL )
        {
            // selected
            for ( int i = 0; i < nodes_num; i++ )
                if ( sel[i] )
                    printf ( fmt, cwd, nodes[i].name );
        }
    else if ( nodes != NULL )
        {
            // under cursor
            struct Node *node = filtered_by_idx ( cur );
            printf ( fmt, cwd, node->name );
        }
}


static int
node_by_name ( const char *name )
{
    for ( int i = 0; i < nodes_num; i++ )
        if ( strcmp ( nodes[i].name, name ) == 0 )
            return i;
    return -1;
}

static void
makedir()
{
    char dir[PATH_MAX];
    if ( askstr ( dir, PATH_MAX - 1, "mkdir: " ) )
        if ( mkdir ( dir, 0711 ) != 0 )
            print_msg ( "%s",  strerror ( errno ) );
}

static void
before_exit()
{
    reset_term();
    if ( nodes != NULL && mode != 0 )
        print_sel();
    if ( ls_colors != NULL )
        free ( ls_colors );
    if ( colors != NULL )
        free ( colors );
    free_node_state();
    filtered_clear();
    nodes_clear();
    char *HOME = getenv ( "HOME" );
    if ( HOME != NULL )
        {
            char file_d[] = "/.cache/sfm/.sfm_d";
            char ffile_d[strlen ( HOME ) + strlen ( file_d ) + 1];
            strcpy ( ffile_d, HOME );
            strcat ( ffile_d, file_d );
            FILE *fp = fopen ( ffile_d, "w" );
            if ( fp == NULL )
                {
                    fprintf ( stderr, "Cannot open file '%s'.\n", ffile_d );
                    exit ( 1 );
                }
            else
                {
                    fprintf ( fp, "%s", cwd );
                    fclose ( fp );
                }
        }
    if ( sfd != 0 )
        close ( sfd );
}

void
print_help ( char *cmd )
{
    cmd = basename ( cmd );
    printf ( "Usage: %s [PARAMS...] [FILE...]\n", cmd );
    printf ( "Params: \n"
             "  -h, --help    Print command line options.\n"
             "  -f            Select file mode\n"
             "  -d            Select directory mode\n\n" );
    printf ( "KEYS\n"
             "       Up  Up\n"
             "       Dn  Down\n"
             "       Lt  Parent\n"
             "       Rt  Open\n"
             "   Home g  Top\n"
             " Down S-g  End\n"
             "     PgUp  Page up\n"
             "     PgDn  Page down\n"
             "        ~  Go HOME\n\n"
             "        .  Toggle hidden\n"
             "        d  Detail mode toggle\n"
             "        /  Filter\n"
             "        s  Sort\n\n"
             "        m  Mark\n"
             "      S-x  Cut\n"
             "      S-c  Copy\n"
             "      S-v  Paste\n"
             "        n  New directory\n"
             "        r  Rename current nodes (massren)\n"
             "        :  Run files actions\n"
             "    Enter  Print current nodes and exit\n\n"
             "        !  Shell\n"
             "      Esc  Exit prompt\n"
             "        ?  Help\n"
             "        q  Quit\n" );
}

int
main ( int argc, char *argv[] )
{
    char opts[] = "hfdm";
    struct option long_options[] =
    {
        {"help", 0, 0, 'h'},
        {"file", 0, 0, 'f'},
        {"dir", 0, 0, 'd'},
        {0, 0, 0, 0}
    };
    while ( true )
        {
            int option_index = 0;
            const int c = getopt_long ( argc, argv, opts, long_options, &option_index );
            if ( c == -1 )
                break;
            switch ( c )
                {
                case 'm':
                    mode |= MODE_MULTI_SELECT;
                    break;
                case 'f':
                    mode |= MODE_SELECT_FILE;
                    break;
                case 'd':
                    mode |= MODE_SELECT_DIR;
                    break;
                case 'h':
                default:
                    print_help ( argv[0] );
                    return 0;
                }
        }
    read_ls_colors();
    char *shellcmd[] = {getenv ( "SHELL" ), NULL};
    char *helpcmd[] = { "/bin/sh", "-c", "sfm -h | less -c", NULL};
    sigset_t mask;
    sigemptyset (&mask );
    sigaddset (&mask, SIGWINCH );
    if ( sigprocmask ( SIG_BLOCK, &mask, NULL ) == -1 )
        die ( "Error: sigprocmask\n" );
    sfd = signalfd (-1, &mask, 0 );
    if ( sfd == -1 )
        die ( "Error: signalfd\n" );
    setup_term();
    atexit ( before_exit );
    const char *file = NULL;
    if ( optind < argc )
        {
            char *path = argv[optind];
            struct stat path_stat;
            if ( stat ( path, &path_stat ) != 0 )
                die ( "Error: %s\n",  strerror ( errno ) );
            if (!S_ISDIR ( path_stat.st_mode ) )
                {
                    file = basename ( path );
                    path = dirname ( path );
                }
            else if (++optind < argc )
                file = argv[optind];
            if ( chdir ( path ) != 0 )
                die ( "Error: %s\n",  strerror ( errno ) );
        }
    read_cwd();
    if ( file != NULL )
        {
            cur = node_by_name ( file );
            if ( cur < 0 )
                cur = 0;
        }
    reprint();
    fflush ( stdout );
    fflush ( stderr );
    struct pollfd fds[2] = {{.fd = sfd, .events = POLLIN}, {.fd = STDIN_FILENO, .events = POLLIN }};
    while ( true )
        {
            int rpoll = poll ( fds, 2, 60000 );
            if ( rpoll == -1 )
                die ( "Error: poll\n" );
            if ( rpoll == 0 )
                continue;
            if ( fds[0].revents & POLLIN )
                {
                    struct signalfd_siginfo fdsi;
                    ssize_t s = read ( sfd, &fdsi, sizeof ( struct signalfd_siginfo ) );
                    if ( s != sizeof ( struct signalfd_siginfo ) )
                        die ( "Error: read signalfd_siginfo\n" );
                    if ( fdsi.ssi_signo == SIGWINCH )
                        {
                            resize();
                            reprint();
                            fflush ( stdout );
                            fflush ( stderr );
                        }
                }
            if ( fds[1].revents & POLLIN )
                {
                    char buf[255];
                    int r = read ( STDIN_FILENO, buf, sizeof ( buf ) - 1 );
                    if ( r < 0 )
                        die ( "Error: %s\n", strerror ( errno ) );
                    buf[r] = '\0';
                    const char *ptr = buf, *end = buf + r;
                    while ( ptr < end )
                        {
                            const int visible_num = ( filtered != NULL ) ? filtered_num : nodes_num;
                            Key key;
                            char chr;
                            ptr = read_input (&key, &chr, ptr );
                            switch ( key )
                                {
                                case KEY_ARROW_DOWN:
                                    if ( cur < visible_num - 1 )
                                        cur++;
                                    reprint();
                                    break;
                                case KEY_ARROW_UP:
                                    if ( cur != 0 )
                                        cur--;
                                    reprint();
                                    break;
                                case KEY_ARROW_RIGHT:
                                    node_open();
                                    break;
                                case KEY_ARROW_LEFT:
                                    cd_up();
                                    break;
                                case KEY_PGUP:
                                    cur -= sz.ws_row - 2;
                                    if ( cur < 0 )
                                        cur = 0;
                                    reprint();
                                    break;
                                case KEY_PGDN:
                                    cur += sz.ws_row - 2;
                                    if ( cur >= visible_num )
                                        cur = visible_num - 1;
                                    reprint();
                                    break;
                                case KEY_HOME: // home
                                    cur = 0;
                                    reprint();
                                    break;
                                case KEY_END:  // end
                                    cur = visible_num - 1;
                                    reprint();
                                    break;
                                case KEY_DELETE:
                                    node_remove();
                                    break;
                                default:
                                    break;
                                }
                            if ( key == KEY_NONE )
                                {
                                    switch ( chr )
                                        {
                                        case 'm':
                                        case ' ':
                                            clear_msg();
                                            if ( sel_file() && cur < visible_num - 1 )
                                                cur++;
                                            reprint();
                                            break;
                                        case 'g':
                                            cur = 0;
                                            reprint();
                                            break;
                                        case 'G':
                                            cur = visible_num - 1;
                                            reprint();
                                            break;
                                        case '~':
                                            clear_msg();
                                            node_state_push();
                                            if ( chdir ( getenv ( "HOME" ) ) )
                                                print_msg ( "%s",  strerror ( errno ) );
                                            read_cwd();
                                            node_state_pop();
                                            reprint();
                                            break;
                                        case '!':
                                            clear_msg();
                                            if ( shellcmd[0] == NULL )
                                                break;
                                            spawn ( shellcmd );
                                            reprint();
                                            break;
                                        case '.':
                                            clear_msg();
                                            hidden = !hidden;
                                            read_cwd();
                                            reprint();
                                            break;
                                        case 'n':
                                            clear_msg();
                                            makedir();
                                            read_cwd();
                                            reprint();
                                            break;
                                        case '/':
                                            search();
                                            reprint();
                                            break;
                                        case 'V':
                                            node_clip ( PASTE );
                                            break;
                                        case 'C':
                                            node_clip ( COPY );
                                            break;
                                        case 'X':
                                            node_clip ( CUT );
                                            break;
                                        case 'd':
                                            clear_msg();
                                            detail = !detail;
                                            reprint();
                                            break;
                                        case 's':
                                            node_sort();
                                            break;
                                        case 'r':
                                            node_rename();
                                            break;
                                        case '?':
                                            clear_msg();
                                            spawn ( helpcmd );
                                            reprint();
                                            break;
                                        case '\r':
                                            clear_msg();
                                            if ( is_selected() )
                                                return 0;
                                            reprint_msg();
                                            break;
                                        case ':':
                                            node_actions();
                                            break;
                                        case 'q':
                                            mode = 0;
                                            return 0;
                                        default:
                                            break;
                                        }
                                }
                        }
                    fflush ( stdout );
                    fflush ( stderr );
                }
        }
    return 0;
}
