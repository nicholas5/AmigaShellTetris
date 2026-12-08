/*
 * tetris.c - text-mode Tetris for the AmigaDOS Shell
 *
 * Uses only dos.library (Input/Output/Read/Write/WaitForChar/SetMode/
 * DateStamp/CheckSignal) and console escape sequences, so it exercises
 * the Shell, raw console mode, timed input and cursor addressing.
 * No stdio, no curses, no graphics.
 *
 * Keys: Left/Right (or A/D) move, Up (or W) rotate, Down (or S) soft drop,
 *       Space hard drop, Q or Ctrl-C quit.
 *
 * Needs a Shell window of at least 22 lines by 50 columns.
 *
 * Build examples (adjust to your toolchain):
 *   SAS/C:  sc tetris.c LINK
 *   VBCC:   vc +aos68k tetris.c -o tetris
 *   GCC:    m68k-amigaos-gcc -noixemul -O2 -o tetris tetris.c
 */

#include <exec/types.h>
#include <dos/dos.h>
#include <proto/dos.h>

#define BW       10          /* board width in cells  */
#define BH       20          /* board height in cells */
#define INFO_COL 26          /* screen column of the side panel */
#define OUTSIZE  6144

enum { K_NONE = 0, K_LEFT, K_RIGHT, K_UP, K_DOWN, K_DROP, K_QUIT };

/* ---- tetromino data --------------------------------------------------- */

static const char *shapes[7][4] = {
    { "....", "XXXX", "....", "...." },   /* I */
    { "XX..", "XX..", "....", "...." },   /* O */
    { ".X..", "XXX.", "....", "...." },   /* T */
    { ".XX.", "XX..", "....", "...." },   /* S */
    { "XX..", ".XX.", "....", "...." },   /* Z */
    { "X...", "XXX.", "....", "...." },   /* J */
    { "..X.", "XXX.", "....", "...." }    /* L */
};
static const int psize[7] = { 4, 2, 3, 3, 3, 3, 3 };

static UBYTE blk[7][4][4][4];            /* [piece][rotation][y][x] */

/* ---- game state ------------------------------------------------------- */

static UBYTE board[BH][BW];              /* 0 = empty, else piece+1 */
static int   cur, rot, px, py, nextp;
static long  score, lines, level;
static int   over;
static ULONG seed;
static BPTR  in, out_fh;
static LONG  base_days, next_drop;

/* ---- output buffer ---------------------------------------------------- */

static char out[OUTSIZE];
static int  olen;

static void put(const char *s) { while (*s && olen < OUTSIZE - 1) out[olen++] = *s++; }
static void putch(char c)      { if (olen < OUTSIZE - 1) out[olen++] = c; }

static void putn(long n)
{
    char t[12];
    int  i = 0;

    if (n < 0) { putch('-'); n = -n; }
    if (n == 0) t[i++] = '0';
    while (n > 0) { t[i++] = (char)('0' + (n % 10)); n /= 10; }
    while (i > 0) putch(t[--i]);
}

static void goto_rc(int row, int col)
{
    put("\033["); putn(row); putch(';'); putn(col); putch('H');
}

static void flush(void)
{
    if (olen > 0) Write(out_fh, out, olen);
    olen = 0;
}

/* ---- time and random -------------------------------------------------- */

/* Time in 1/50 s ticks since the program started. */
static LONG ticks_now(void)
{
    struct DateStamp ds;

    DateStamp(&ds);
    return (ds.ds_Days - base_days) * 4320000L
         + ds.ds_Minute * 3000L
         + ds.ds_Tick;
}

static int rnd7(void)
{
    seed = seed * 1103515245UL + 12345UL;
    return (int)((seed >> 16) % 7);
}

/* ---- game logic ------------------------------------------------------- */

static void init_blocks(void)
{
    int p, r, x, y, n;

    for (p = 0; p < 7; p++) {
        n = psize[p];
        for (y = 0; y < 4; y++)
            for (x = 0; x < 4; x++)
                blk[p][0][y][x] = (UBYTE)(shapes[p][y][x] == 'X');
        for (r = 1; r < 4; r++)
            for (y = 0; y < n; y++)
                for (x = 0; x < n; x++)
                    blk[p][r][x][n - 1 - y] = blk[p][r - 1][y][x];
    }
}

static int fits(int p, int r, int x0, int y0)
{
    int x, y, bx, by;

    for (y = 0; y < 4; y++)
        for (x = 0; x < 4; x++) {
            if (!blk[p][r][y][x]) continue;
            bx = x0 + x;
            by = y0 + y;
            if (bx < 0 || bx >= BW || by >= BH) return 0;
            if (by >= 0 && board[by][bx]) return 0;
        }
    return 1;
}

static int interval(void)
{
    int t = 50 - (int)level * 4;
    return t < 4 ? 4 : t;
}

static void spawn(void)
{
    cur   = nextp;
    nextp = rnd7();
    rot   = 0;
    px    = 3;
    py    = 0;
    if (!fits(cur, rot, px, py)) over = 1;
}

static void clear_lines(void)
{
    static const long pts[5] = { 0, 40, 100, 300, 1200 };
    int y, x, k, full, n = 0;

    for (y = BH - 1; y >= 0; y--) {
        full = 1;
        for (x = 0; x < BW; x++)
            if (!board[y][x]) { full = 0; break; }
        if (!full) continue;
        for (k = y; k > 0; k--)
            for (x = 0; x < BW; x++)
                board[k][x] = board[k - 1][x];
        for (x = 0; x < BW; x++) board[0][x] = 0;
        n++;
        y++;                              /* re-check this row */
    }
    if (n) {
        score += pts[n] * (level + 1);
        lines += n;
        level  = lines / 10;
    }
}

static void lock_piece(void)
{
    int x, y;

    for (y = 0; y < 4; y++)
        for (x = 0; x < 4; x++)
            if (blk[cur][rot][y][x] && py + y >= 0)
                board[py + y][px + x] = (UBYTE)(cur + 1);
    clear_lines();
    spawn();
    next_drop = ticks_now() + interval();
}

static int try_move(int dx, int dy)
{
    if (!fits(cur, rot, px + dx, py + dy)) return 0;
    px += dx;
    py += dy;
    return 1;
}

static void try_rotate(void)
{
    static const int kicks[5] = { 0, -1, 1, -2, 2 };
    int i, nr = (rot + 1) & 3;

    for (i = 0; i < 5; i++)
        if (fits(cur, nr, px + kicks[i], py)) {
            rot = nr;
            px += kicks[i];
            return;
        }
}

static void hard_drop(void)
{
    while (try_move(0, 1)) score += 2;
    lock_piece();
}

/* ---- input ------------------------------------------------------------ */

static int read_key(void)
{
    UBYTE c, d;

    if (Read(in, &c, 1) != 1) return K_QUIT;

    if (c == 0x9B || c == 0x1B) {         /* CSI, or ESC [ */
        if (c == 0x1B) {
            if (!WaitForChar(in, 20000L) || Read(in, &c, 1) != 1 || c != '[')
                return K_NONE;
        }
        for (;;) {                        /* skip parameters to final byte */
            if (!WaitForChar(in, 20000L) || Read(in, &d, 1) != 1) return K_NONE;
            if (d >= 0x40 && d <= 0x7E) break;
        }
        switch (d) {
            case 'A': return K_UP;
            case 'B': return K_DOWN;
            case 'C': return K_RIGHT;
            case 'D': return K_LEFT;
        }
        return K_NONE;
    }

    if (c >= 'A' && c <= 'Z') c = (UBYTE)(c + ('a' - 'A'));
    switch (c) {
        case 'a': return K_LEFT;
        case 'd': return K_RIGHT;
        case 'w': return K_UP;
        case 's': return K_DOWN;
        case ' ': return K_DROP;
        case 'q':
        case 3:   return K_QUIT;          /* Ctrl-C arrives as a char in raw mode */
    }
    return K_NONE;
}

/* ---- drawing ---------------------------------------------------------- */

static void put_cell(int v)
{
    if (v == 0) { put("\033[0m  "); return; }
    put("\033[4"); putch((char)('0' + v)); put("m  ");
}

static void draw(void)
{
    UBYTE tmp[BH][BW];
    int   x, y, last, v;

    for (y = 0; y < BH; y++)
        for (x = 0; x < BW; x++)
            tmp[y][x] = board[y][x];

    if (!over)
        for (y = 0; y < 4; y++)
            for (x = 0; x < 4; x++)
                if (blk[cur][rot][y][x]) {
                    int by = py + y, bx = px + x;
                    if (by >= 0 && by < BH && bx >= 0 && bx < BW)
                        tmp[by][bx] = (UBYTE)(cur + 1);
                }

    for (y = 0; y < BH; y++) {
        goto_rc(y + 1, 1);
        put("|");
        last = -1;
        for (x = 0; x < BW; x++) {
            v = tmp[y][x];
            if (v != last) { put_cell(v); last = v; }
            else           { put("  "); }
        }
        put("\033[0m|");
    }
    goto_rc(BH + 1, 1);
    put("+--------------------+");

    goto_rc(2, INFO_COL);  put("AMIGA TETRIS");
    goto_rc(4, INFO_COL);  put("Score "); putn(score);
    goto_rc(5, INFO_COL);  put("Lines "); putn(lines);
    goto_rc(6, INFO_COL);  put("Level "); putn(level);
    goto_rc(8, INFO_COL);  put("Next");

    for (y = 0; y < 4; y++) {
        goto_rc(9 + y, INFO_COL);
        for (x = 0; x < 4; x++)
            put_cell(blk[nextp][0][y][x] ? nextp + 1 : 0);
        put("\033[0m");
    }

    goto_rc(14, INFO_COL); put("Left/Right  move");
    goto_rc(15, INFO_COL); put("Up          rotate");
    goto_rc(16, INFO_COL); put("Down        soft drop");
    goto_rc(17, INFO_COL); put("Space       hard drop");
    goto_rc(18, INFO_COL); put("Q           quit");

    if (over) { goto_rc(20, INFO_COL); put("GAME OVER - press a key"); }

    flush();
}

/* ---- main ------------------------------------------------------------- */

int main(void)
{
    struct DateStamp ds;
    int  running = 1, dirty = 1, k;
    LONG t;

    in     = Input();
    out_fh = Output();

    if (!IsInteractive(in)) {
        PutStr("tetris: needs an interactive Shell window\n");
        return RETURN_FAIL;
    }

    DateStamp(&ds);
    base_days = ds.ds_Days;
    seed      = (ULONG)(ds.ds_Minute * 3000L + ds.ds_Tick) | 1UL;

    init_blocks();
    nextp = rnd7();
    spawn();
    next_drop = ticks_now() + interval();

    SetMode(in, 1);                       /* raw: keys arrive immediately */
    put("\f\033[0 p");                    /* clear window, hide cursor    */
    flush();

    while (running) {
        if (CheckSignal(SIGBREAKF_CTRL_C)) break;

        if (dirty) { draw(); dirty = 0; }

        if (WaitForChar(in, 20000L)) {    /* wait up to 20 ms for a key */
            k = read_key();
            if (over) {
                if (k != K_NONE) running = 0;
            } else {
                switch (k) {
                    case K_LEFT:  try_move(-1, 0);                      break;
                    case K_RIGHT: try_move(1, 0);                       break;
                    case K_UP:    try_rotate();                         break;
                    case K_DOWN:  if (try_move(0, 1)) score++;          break;
                    case K_DROP:  hard_drop();                          break;
                    case K_QUIT:  running = 0;                          break;
                    default:                                            break;
                }
            }
            dirty = 1;
        }

        if (!over) {
            t = ticks_now();
            if (t >= next_drop) {
                if (!try_move(0, 1)) lock_piece();
                next_drop = ticks_now() + interval();
                dirty = 1;
            }
        }
    }

    SetMode(in, 0);                       /* back to cooked mode */
    put("\033[0m\033[ p");                /* normal colours, show cursor */
    goto_rc(BH + 3, 1);
    flush();
    return RETURN_OK;
}
