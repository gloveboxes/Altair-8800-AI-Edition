/* Draw-one Klondike Solitaire for dcc / CP/M and an 80x30 VT100 terminal. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "DXSVC.H"

enum {
    COLS = 7, WASTE = COLS, HOME = WASTE + 1, PILES = HOME + 4, STOCK = PILES,
    RANKS = 13, CARDS = 52, STOCK_SIZE = 24, COLUMN_SIZE = 19,
    HISTORY_SIZE = 1024, UNDO_LIMIT = 16,
    EMPTY = 255, BACK = 254,
    KEY_UP = 256, KEY_DOWN, KEY_LEFT, KEY_RIGHT
};

typedef unsigned char Card;

struct Column {
    unsigned char size;
    unsigned char hidden;
    Card cards[COLUMN_SIZE];
};

struct Deal {
    struct Column columns[COLS];
    Card stock[STOCK_SIZE];
    Card waste[STOCK_SIZE];
    unsigned char stock_size;
    unsigned char waste_size;
    unsigned char home[4];
};

struct Pick {
    int pile;
    int index;
};

struct UndoStep {
    struct Deal deal;
    struct Pick source;
};

extern int bdos(int func, int val);

static const char *const ranks[] = {
    "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"
};
static const char suits[] = "CDHS";

static struct Deal deal;
static struct UndoStep undo_steps[UNDO_LIMIT];
static unsigned undo_next, undo_count;
static uint32_t position_history[HISTORY_SIZE];
static unsigned positions_seen;
static struct Pick focus, held, tip;
static int tip_target;
static bool tip_draw;
static char tip_text[75];
static const char *message;
static char console_buffer[4096];
static uint32_t shuffle_state;
static bool sound_available, sound_enabled;

static inline void play_sound(int priority, int preset)
{
    if (sound_enabled)
        snd_preset(priority, preset);
}

static inline void card_tick(int hz)
{
    if (sound_enabled)
        snd_tone(1, hz, 28);
}

static void toggle_sound(void)
{
    if (!sound_available)
        return;
    sound_enabled = !sound_enabled;
    if (sound_enabled)
        card_tick(523);
    else
        snd_stop();
}

static inline int rank(Card card)
{
    return card % RANKS + 1;
}

static inline int suit(Card card)
{
    return card / RANKS;
}

static inline bool red(Card card)
{
    int s = suit(card);
    return s == 1 || s == 2;
}

static inline Card home_card(int s, int r)
{
    return (Card)(s * RANKS + r - 1);
}

static inline Card top(const Card *cards, int size)
{
    return size ? cards[size - 1] : EMPTY;
}

static inline bool fits_home(const struct Deal *state, Card card)
{
    return rank(card) == state->home[suit(card)] + 1;
}

static inline bool fits_column(const struct Deal *state, Card card, int column)
{
    const struct Column *col = &state->columns[column];
    Card bottom = top(col->cards, col->size);

    if (bottom == EMPTY)
        return rank(card) == RANKS;
    return rank(card) + 1 == rank(bottom) && red(card) != red(bottom);
}

static inline void clear_tip(void)
{
    tip.pile = -1;
    tip_target = -1;
    tip_draw = false;
}

static inline void focus_on(int pile)
{
    focus.pile = pile;
    if (pile == tip.pile)
        focus.index = tip.index;
    else
        focus.index = pile < COLS && deal.columns[pile].size
                      ? deal.columns[pile].size - 1 : 0;
}

static inline int upper_pile(int column)
{
    if (column == 0)
        return STOCK;
    if (column < 3)
        return WASTE;
    return HOME + column - 3;
}

static inline int pile_column(int pile)
{
    if (pile < COLS)
        return pile;
    if (pile == STOCK)
        return 0;
    if (pile == WASTE)
        return 1;
    return pile - HOME + 3;
}

static void seed_shuffle(void)
{
    unsigned char bytes[4];
    int diagnostics = svc_error_output(0);
    int length = svc_operation_send(SERVICE_GROUP_UTILITY, 0, NULL, 0, bytes, 2);

    if (length == 2)
        length = svc_operation_send(SERVICE_GROUP_UTILITY, 0, NULL, 0, bytes + 2, 2);
    svc_error_output(diagnostics);

    /* The interactive SBC emulator supports timers but has no utility worker. */
    if (length != 2)
        svc_access_stopwatch(2, 2, bytes);

    shuffle_state = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
                    ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    if (!shuffle_state)
        shuffle_state = 1;
}

static inline unsigned shuffle_word(void)
{
    shuffle_state ^= shuffle_state << 13;
    shuffle_state ^= shuffle_state >> 17;
    shuffle_state ^= shuffle_state << 5;
    return (unsigned)(shuffle_state >> 16);
}

static inline uint32_t hash_byte(uint32_t hash, uint8_t byte)
{
    return ((hash << 5) + hash) ^ byte;
}

static uint32_t position_hash(const struct Deal *state)
{
    const struct Column *ordered[COLS];
    int count = 0;
    uint32_t hash = 5381u;

    /* Order nonempty columns by their unique first card. A whole stack
       moved to a different empty slot is the same search position. */
    for (int c = 0; c < COLS; c++) {
        const struct Column *col = &state->columns[c];
        if (!col->size)
            continue;
        int i = count++;
        while (i && ordered[i - 1]->cards[0] > col->cards[0]) {
            ordered[i] = ordered[i - 1];
            i--;
        }
        ordered[i] = col;
    }
    hash = hash_byte(hash, count);
    for (int c = 0; c < count; c++) {
        const struct Column *col = ordered[c];
        hash = hash_byte(hash, col->size);
        hash = hash_byte(hash, col->hidden);
        for (int i = 0; i < col->size; i++)
            hash = hash_byte(hash, col->cards[i]);
    }
    for (int s = 0; s < 4; s++)
        hash = hash_byte(hash, state->home[s]);
    hash = hash_byte(hash, state->stock_size);
    for (int i = 0; i < state->stock_size; i++)
        hash = hash_byte(hash, state->stock[i]);
    hash = hash_byte(hash, state->waste_size);
    for (int i = 0; i < state->waste_size; i++)
        hash = hash_byte(hash, state->waste[i]);
    return hash ? hash : 1;
}

/* Callers leave at least one slot free so a probe always terminates. */
static unsigned history_slot(uint32_t hash)
{
    unsigned slot = ((unsigned)hash ^ (unsigned)(hash >> 16)) & (HISTORY_SIZE - 1);

    while (position_history[slot] && position_history[slot] != hash)
        slot = (slot + 1) & (HISTORY_SIZE - 1);
    return slot;
}

static void remember_position(void)
{
    if (positions_seen < HISTORY_SIZE) {
        uint32_t hash = position_hash(&deal);
        unsigned slot = history_slot(hash);

        if (!position_history[slot]) {
            position_history[slot] = hash;
            positions_seen++;
        }
    }
}

static bool position_seen(const struct Deal *state)
{
    return position_history[history_slot(position_hash(state))] != 0;
}

static void new_deal(void)
{
    Card deck[CARDS];
    int next = 0;

    memset(&deal, 0, sizeof(deal));
    for (int i = 0; i < CARDS; i++)
        deck[i] = i;
    for (int i = CARDS - 1; i > 0; i--) {
        unsigned range = (unsigned)i + 1;
        unsigned limit = 65535u - ((65535u % range + 1u) % range);
        unsigned value;
        Card saved = deck[i];

        do {
            value = shuffle_word();
        } while (value > limit);
        value %= range;
        deck[i] = deck[value];
        deck[value] = saved;
    }
    for (int row = 0; row < COLS; row++) {
        for (int c = row; c < COLS; c++)
            deal.columns[c].cards[row] = deck[next++];
        deal.columns[row].size = row + 1;
        deal.columns[row].hidden = row;
    }
    while (next < CARDS)
        deal.stock[deal.stock_size++] = deck[next++];
    memset(position_history, 0, sizeof(position_history));
    positions_seen = 0;
    remember_position();
    undo_next = 0;
    undo_count = 0;
    held.pile = -1;
    clear_tip();
    focus_on(0);
    message = "Build each suit from ace to king. Press T for a tip.";
    play_sound(1, SND_RELOAD);
}

static void save_undo(const struct Pick *source)
{
    struct UndoStep *step = &undo_steps[undo_next];

    memcpy(&step->deal, &deal, sizeof(deal));
    step->source.pile = source->pile;
    step->source.index = source->index;
    undo_next = (undo_next + 1) % UNDO_LIMIT;
    if (undo_count < UNDO_LIMIT)
        undo_count++;
}

static void undo_action(void)
{
    const struct UndoStep *step;

    if (!undo_count) {
        message = "There is no action to undo.";
        return;
    }
    undo_next = (undo_next + UNDO_LIMIT - 1) % UNDO_LIMIT;
    undo_count--;
    step = &undo_steps[undo_next];
    memcpy(&deal, &step->deal, sizeof(deal));
    clear_tip();
    held.pile = -1;
    focus.pile = step->source.pile;
    focus.index = step->source.index;
    message = "Undid the last action.";
    play_sound(2, SND_MENU_CANCEL);
}

static void apply_draw(struct Deal *state)
{
    if (state->stock_size)
        state->waste[state->waste_size++] = state->stock[--state->stock_size];
    else
        while (state->waste_size)
            state->stock[state->stock_size++] = state->waste[--state->waste_size];
}

static void draw_stock(void)
{
    if (deal.stock_size || deal.waste_size) {
        bool recycled = deal.stock_size == 0;

        message = recycled ? "Recycled the waste. Press R to draw." : "Drew one card.";
        save_undo(&focus);
        apply_draw(&deal);
        remember_position();
        clear_tip();
        held.pile = -1;
        if (recycled)
            play_sound(1, SND_RELOAD);
        else
            card_tick(392);
    } else {
        message = "The stock and waste are empty.";
    }
}

static Card picked_card(const struct Pick *pick)
{
    int pile = pick->pile;
    if (pile < 0 || pile >= PILES)
        return EMPTY;
    if (pile < COLS) {
        const struct Column *col = &deal.columns[pile];
        if (pick->index >= col->hidden && pick->index < col->size)
            return col->cards[pick->index];
        return EMPTY;
    }
    if (pile == WASTE)
        return top(deal.waste, deal.waste_size);
    pile -= HOME;
    return deal.home[pile] ? home_card(pile, deal.home[pile]) : EMPTY;
}

static inline int run_size(const struct Pick *pick)
{
    return pick->pile < COLS ? deal.columns[pick->pile].size - pick->index : 1;
}

static bool legal_move(const struct Pick *pick, int target)
{
    Card card = picked_card(pick);

    if (card == EMPTY || target < 0 || target >= PILES || target == pick->pile || target == WASTE)
        return false;
    if (target < COLS)
        return deal.columns[target].size + run_size(pick) <= COLUMN_SIZE &&
               fits_column(&deal, card, target);
    return pick->pile < HOME && run_size(pick) == 1
           && suit(card) == target - HOME && fits_home(&deal, card);
}

static inline int home_total(void)
{
    return deal.home[0] + deal.home[1] + deal.home[2] + deal.home[3];
}

static void apply_move(struct Deal *state, const struct Pick *pick, int target, Card card)
{
    int source = pick->pile;

    if (target < COLS) {
        struct Column *to = &state->columns[target];

        if (source < COLS) {
            const struct Column *from = &state->columns[source];
            int count = from->size - pick->index;
            memcpy(to->cards + to->size, from->cards + pick->index, count);
            to->size += count;
        } else {
            to->cards[to->size++] = card;
        }
    } else {
        state->home[target - HOME]++;
    }
    if (source < COLS) {
        struct Column *from = &state->columns[source];
        from->size = pick->index;
        if (from->hidden && from->hidden == from->size)
            from->hidden--;
    } else if (source == WASTE) {
        state->waste_size--;
    } else {
        state->home[source - HOME]--;
    }
}

static void move_cards(const struct Pick *pick, int target)
{
    bool revealed, won;

    if (!legal_move(pick, target)) {
        if (pick->pile == tip.pile && target == tip_target && pick->index != tip.index)
            message = "Press T to select the full suggested run, then pick it up.";
        else if (target >= HOME && target < PILES)
            message = "Foundations take one card of the matching suit in ace-to-king order.";
        else
            message = "That move is blocked. Choose another pile or press Esc.";
        card_tick(220);
        return;
    }
    revealed = pick->pile < COLS && pick->index > 0 &&
               pick->index == deal.columns[pick->pile].hidden;
    save_undo(pick);
    apply_move(&deal, pick, target, picked_card(pick));
    remember_position();
    clear_tip();
    held.pile = -1;
    focus_on(target);
    won = home_total() == CARDS;
    message = won ? "All four foundations are complete." : "Moved.";
    if (won)
        play_sound(4, SND_FANFARE);
    else if (target >= HOME)
        play_sound(2, SND_MENU_CONFIRM);
    else if (revealed) {
        if (sound_enabled)
            snd_sweep(2, 440, 698, 65);
    } else {
        card_tick(659);
    }
}

enum TipScore {
    TIP_FOUNDATION_RETURN = 4,
    TIP_REARRANGE = 10,
    TIP_LATER_DRAW = 18,
    TIP_UNSAFE_HOME = 25,
    TIP_FREE_COLUMN = 30,
    TIP_NEXT_DRAW = 38,
    TIP_PLAY_WASTE = 42,
    TIP_REVEAL_UNSAFE = 60,
    TIP_REVEAL = 64,
    TIP_SAFE_HOME = 80,
    TIP_WIN = 100,
    REVEAL_BONUS = 44
};

static bool can_play_waste(const struct Deal *state, Card card)
{
    if (card == EMPTY)
        return false;
    if (fits_home(state, card))
        return true;
    for (int c = 0; c < COLS; c++) {
        if (fits_column(state, card, c))
            return true;
    }
    return false;
}

static int draw_score(void)
{
    /* Draw from the top of stock, then from the oldest waste after recycling.
       The card already available at the waste top is a move, not a draw. */
    for (int i = deal.stock_size - 1; i >= 0; i--) {
        if (can_play_waste(&deal, deal.stock[i]))
            return i == deal.stock_size - 1 ? TIP_NEXT_DRAW : TIP_LATER_DRAW;
    }
    for (int i = 0; i + 1 < deal.waste_size; i++) {
        if (can_play_waste(&deal, deal.waste[i]))
            return TIP_LATER_DRAW;
    }
    return 0;
}

static inline bool safe_home(const struct Deal *state, Card card)
{
    int r = rank(card);
    if (r <= 2)
        return true;
    if (red(card))
        return state->home[0] >= r - 1 && state->home[3] >= r - 1;
    return state->home[1] >= r - 1 && state->home[2] >= r - 1;
}

static int tip_score(const struct Pick *pick, int target, Card card)
{
    int source = pick->pile;
    bool reveals = source < COLS && pick->index &&
                   pick->index == deal.columns[source].hidden;

    if (target >= HOME) {
        if (home_total() == CARDS - 1)
            return TIP_WIN;
        if (safe_home(&deal, card))
            return TIP_SAFE_HOME;
        return reveals ? TIP_REVEAL_UNSAFE : TIP_UNSAFE_HOME;
    }
    if (reveals)
        return TIP_REVEAL;
    if (source == WASTE)
        return TIP_PLAY_WASTE;
    if (source >= HOME)
        return TIP_FOUNDATION_RETURN;
    if (!pick->index && deal.columns[target].size)
        return TIP_FREE_COLUMN;
    return TIP_REARRANGE;
}

enum ProgressFlags {
    READY_REVEAL = (1 << COLS) - 1,
    READY_HOME = 15 << COLS,
    READY_WASTE = 1 << (COLS + 4)
};

static unsigned known_progress(const struct Deal *state, bool consider_waste, Card omit_home)
{
    unsigned ready = 0;

    for (int c = 0; c < COLS; c++) {
        const struct Column *col = &state->columns[c];
        if (!col->size)
            continue;
        Card bottom = col->cards[col->size - 1];
        if (bottom != omit_home && fits_home(state, bottom) && safe_home(state, bottom))
            ready |= 1u << (COLS + suit(bottom));
        if (col->hidden) {
            Card first = col->cards[col->hidden];
            if (col->size == col->hidden + 1 && fits_home(state, first)) {
                ready |= 1u << c;
                continue;
            }
            for (int d = 0; d < COLS; d++) {
                if (d != c && fits_column(state, first, d)) {
                    ready |= 1u << c;
                    break;
                }
            }
        }
    }
    if (consider_waste) {
        Card waste = top(state->waste, state->waste_size);
        if (can_play_waste(state, waste)) {
            ready |= READY_WASTE;
            if (fits_home(state, waste) && safe_home(state, waste))
                ready |= 1u << (COLS + suit(waste));
        }
    }
    return ready;
}

static int setup_score(int score, unsigned added)
{
    if (added & READY_REVEAL)
        score += REVEAL_BONUS;
    else if (added & READY_HOME)
        score += 22;
    else if (added & READY_WASTE)
        score += 16;
    return score < TIP_REVEAL_UNSAFE ? score : TIP_REVEAL_UNSAFE - 1;
}

static void card_name(Card card, char name[4])
{
    int length = strlen(ranks[rank(card) - 1]);

    memcpy(name, ranks[rank(card) - 1], length);
    name[length] = suits[suit(card)];
    name[length + 1] = '\0';
}

static void describe_tip(bool carrying)
{
    char first[4], last[4] = "";
    char source[18], target[25];

    card_name(picked_card(&tip), first);
    if (tip.pile < COLS) {
        const struct Column *col = &deal.columns[tip.pile];
        if (run_size(&tip) > 1)
            card_name(top(col->cards, col->size), last);
        snprintf(source, sizeof(source), "column %d", tip.pile + 1);
    } else if (tip.pile == WASTE) {
        strcpy(source, "the waste");
    } else {
        snprintf(source, sizeof(source), "the %c foundation", suits[tip.pile - HOME]);
    }

    if (tip_target >= HOME) {
        snprintf(target, sizeof(target), "to the %c foundation", suits[tip_target - HOME]);
    } else {
        const struct Column *col = &deal.columns[tip_target];
        if (col->size) {
            char bottom[4];
            card_name(top(col->cards, col->size), bottom);
            snprintf(target, sizeof(target), "onto %s in column %d", bottom, tip_target + 1);
        } else {
            snprintf(target, sizeof(target), "to empty column %d", tip_target + 1);
        }
    }
    if (carrying)
        snprintf(tip_text, sizeof(tip_text), "Holding %s%s%s. Move %s.",
                 first, last[0] ? " through " : "", last, target);
    else
        snprintf(tip_text, sizeof(tip_text), "Tip: move %s%s%s from %s %s.",
                 first, last[0] ? " through " : "", last, source, target);
    message = tip_text;
}

static void find_tip(void)
{
    int best = 0;
    unsigned current_progress = 0;
    bool have_progress = false;
    struct Deal trial;

    if (positions_seen == HISTORY_SIZE) {
        message = "Tip history is full. You can keep playing or press N for a new deal.";
        return;
    }

    for (int s = 0; s < PILES; s++) {
        int start = 0;
        int end = 1;
        if (s < COLS) {
            start = deal.columns[s].hidden;
            end = deal.columns[s].size;
        }
        for (int i = start; i < end; i++) {
            struct Pick pick;
            pick.pile = s;
            pick.index = i;
            Card card = picked_card(&pick);
            bool tried_empty = false;
            if (card == EMPTY)
                continue;
            for (int d = 0; d < PILES; d++) {
                if (!legal_move(&pick, d))
                    continue;
                if (d < COLS && !deal.columns[d].size) {
                    /* Each empty column represents the same resulting position. */
                    if (tried_empty)
                        continue;
                    tried_empty = true;
                }
                int score = tip_score(&pick, d, card);
                bool setup = score < TIP_REVEAL_UNSAFE;
                if (setup ? (best >= TIP_REVEAL_UNSAFE || score + REVEAL_BONUS <= best)
                          : score <= best)
                    continue;
                memcpy(&trial, &deal, sizeof(trial));
                apply_move(&trial, &pick, d, card);
                /* Stop at an actual reveal. Setup moves get credit for new
                   opportunities with known cards, excluding a direct reversal. */
                if (setup) {
                    if (!have_progress) {
                        current_progress = known_progress(&deal, true, EMPTY);
                        have_progress = true;
                    }
                    Card omit_home = s >= HOME ? card : EMPTY;
                    unsigned ready = known_progress(&trial, s != WASTE, omit_home);
                    score = setup_score(score, ready & ~current_progress);
                }
                if (score <= best || position_seen(&trial))
                    continue;
                best = score;
                tip.pile = s;
                tip.index = i;
                tip_target = d;
            }
        }
    }
    if (best < TIP_NEXT_DRAW && draw_score() > best) {
        memcpy(&trial, &deal, sizeof(trial));
        apply_draw(&trial);
        if (!position_seen(&trial)) {
            clear_tip();
            tip_draw = true;
            message = deal.stock_size ? "Tip: press Space or R to draw from stock."
                                      : "Tip: press Space or R to recycle the waste.";
            return;
        }
    }
    if (best) {
        describe_tip(false);
    } else {
        message = "Tip: no new move found. Try U to backtrack or N for a new deal.";
    }
}

static inline void cursor(int row, int col)
{
    printf("\033[%d;%dH", row, col);
}

enum CardPart {
    CARD_FRONT, CARD_CORNER, CARD_BASE
};

enum TipMark {
    NO_TIP_MARK, TIP_SOURCE, TIP_TARGET, TIP_RUN
};

enum {
    CARD_LEFT = 6, CARD_STEP = 10, TOP_CARD_ROW = 2, TABLEAU_ROW = 8, STATUS_ROW = 29
};

#define FELT "\033[37;42m\033[38;2;153;177;156;48;2;38;73;60m"
#define BACK_COLORS "\033[37;42m\033[38;2;140;156;135;48;2;79;98;83m"
#define BLACK_FACE "\033[37;40m\033[38;2;255;246;237;48;2;20;20;20m"
#define RED_FACE "\033[37;41m\033[38;2;255;246;237;48;2;140;38;55m"
#define SELECT_EDGE "\033[30;46m\033[38;2;36;44;39;48;2;142;190;195m"
#define TIP_EDGE "\033[30;43m\033[38;2;59;45;26;48;2;226;192;121m"
#define VT_GRAPHICS "\033(0"
#define VT_ASCII "\033(B"

static inline bool selected_at(int pile, int index)
{
    return (focus.pile == pile && index >= focus.index) ||
           (held.pile == pile && index >= held.index);
}

static inline enum TipMark tip_mark(int pile, int index, bool destination)
{
    if (tip.pile == pile && index >= tip.index)
        return index == tip.index ? TIP_SOURCE : TIP_RUN;
    if (destination && tip_target == pile)
        return TIP_TARGET;
    return NO_TIP_MARK;
}

static inline void face_color(Card card)
{
    if (card == BACK)
        fputs(BACK_COLORS, stdout);
    else if (card == EMPTY)
        fputs(FELT, stdout);
    else
        fputs(red(card) ? RED_FACE : BLACK_FACE, stdout);
}

static inline void edge_color(Card card, bool selected, enum TipMark mark)
{
    if (selected)
        fputs(SELECT_EDGE, stdout);
    else if (mark != NO_TIP_MARK)
        fputs(TIP_EDGE, stdout);
    else
        face_color(card);
}

static inline void card_cap(Card card, int label)
{
    /* Digits and capital letters have the same glyphs in both sets. */
    face_color(card);
    fputs(VT_GRAPHICS "lqqq", stdout);
    putchar(label);
    fputs("qqqk" VT_ASCII, stdout);
}

static void card_line(Card card, enum CardPart part, bool selected, enum TipMark mark)
{
    static const char tip_marks[] = " >[ ";
    bool highlighted = selected || mark != NO_TIP_MARK;
    const char *label;
    char symbol;

    edge_color(card, selected, mark);
    if (part == CARD_BASE) {
        fputs(VT_GRAPHICS "mqqqqqqqj" VT_ASCII, stdout);
    } else {
        fputs(VT_GRAPHICS "x" VT_ASCII, stdout);
        if (highlighted)
            face_color(card);

        if (card == BACK) {
            fputs(part == CARD_FRONT ? VT_GRAPHICS " qqqq " VT_ASCII
                                     : VT_GRAPHICS "   `   " VT_ASCII, stdout);
        } else if (card == EMPTY) {
            fputs(part == CARD_FRONT ? "   .  " : "       ", stdout);
        } else {
            label = ranks[rank(card) - 1];
            symbol = suits[suit(card)];
            if (part == CARD_FRONT) {
                putchar(label[0]);
                putchar(label[1] ? label[1] : ' ');
                putchar(' ');
                putchar(symbol);
                fputs("  ", stdout);
            } else {
                fputs("   ", stdout);
                putchar(symbol);
                putchar(' ');
                putchar(label[1] ? label[0] : ' ');
                putchar(label[1] ? label[1] : label[0]);
            }
        }
        if (part == CARD_FRONT)
            putchar(tip_marks[mark]);
        if (highlighted)
            edge_color(card, selected, mark);
        fputs(VT_GRAPHICS "x" VT_ASCII, stdout);
    }
    fputs(FELT, stdout);
}

static inline int card_column(int slot)
{
    return CARD_LEFT + slot * CARD_STEP;
}

static void draw_frame(void)
{
    fputs(VT_ASCII "\033[0m\033[2J\033[?25l", stdout);
    cursor(1, 4);
    fputs("\033[1;37mSOLITAIRE  /  KLONDIKE\033[0m", stdout);
    fputs(FELT, stdout);
    for (int row = 2; row < STATUS_ROW; row++) {
        cursor(row, 2);
        for (int col = 0; col < 77; col++)
            putchar(' ');
    }
    fputs("\033[0m", stdout);
    cursor(30, 2);
    fputs("1-7/CDHS Move W Pick A Pile Arrows+SPC R Draw T Tip U Undo N New M Sound Esc Q", stdout);
}

static void draw_full_card(int row, int column, Card card, bool selected,
                           enum TipMark mark, int label)
{
    cursor(row, column);
    card_cap(card, label);
    for (int part = CARD_FRONT; part <= CARD_BASE; part++) {
        cursor(row + 1 + part, column);
        card_line(card, part, selected, mark);
    }
}

static void draw_sound_status(void)
{
    cursor(1, 48);
    fputs("\033[0m", stdout);
    fputs(!sound_available ? "M:N/A" : sound_enabled ? "M:ON " : "M:OFF", stdout);
}

static void draw_board(void)
{
    static int last_rows;
    int rows = 1;

    cursor(1, 29);
    printf("STOCK %2d  WASTE %2d", (int)deal.stock_size, (int)deal.waste_size);
    draw_sound_status();
    cursor(1, 55);
    printf("FOUNDATION  %2d / 52", home_total());
    draw_full_card(TOP_CARD_ROW, card_column(pile_column(STOCK)),
                   deal.stock_size ? BACK : EMPTY, selected_at(STOCK, 0),
                   tip_draw ? TIP_SOURCE : NO_TIP_MARK, 'R');
    draw_full_card(TOP_CARD_ROW, card_column(pile_column(WASTE)), top(deal.waste, deal.waste_size),
                   selected_at(WASTE, 0), tip_mark(WASTE, 0, false), 'W');
    for (int s = 0; s < 4; s++) {
        draw_full_card(TOP_CARD_ROW, card_column(pile_column(HOME + s)),
                       deal.home[s] ? home_card(s, deal.home[s]) : EMPTY,
                       selected_at(HOME + s, 0), tip_mark(HOME + s, 0, true), suits[s]);
    }
    for (int c = 0; c < COLS; c++) {
        const struct Column *col = &deal.columns[c];

        cursor(TABLEAU_ROW - 1, card_column(c));
        card_cap(col->hidden ? BACK : col->size ? col->cards[0] : EMPTY, '1' + c);
        if (col->size > rows)
            rows = col->size;
    }
    fputs(FELT, stdout);
    /* The deepest column reaches row 28 after its corner and base. */
    for (int i = 0; i < rows + 2 || i < last_rows + 2; i++) {
        cursor(TABLEAU_ROW + i, CARD_LEFT);
        for (int c = 0; c < COLS; c++) {
            const struct Column *col = &deal.columns[c];
            int bottom = col->size ? col->size - 1 : 0;
            if (i <= bottom + 2) {
                int index = i < bottom ? i : bottom;
                Card card = EMPTY;
                if (index < col->hidden)
                    card = BACK;
                else if (col->size)
                    card = col->cards[index];
                card_line(card, i - index, selected_at(c, index),
                          tip_mark(c, index, index == bottom));
                putchar(' ');
            } else {
                fputs("          ", stdout);
            }
        }
    }
    last_rows = rows;
    cursor(STATUS_ROW, 4);
    printf("\033[0;1;37m%-74s\033[0m", message);
    fflush(stdout);
}

static int read_key(void)
{
    static int escape_state;
    static int pending_key;
    static bool after_return;
    int key = pending_key;
    bool skip_lf;

    pending_key = 0;
    if (!key)
        key = bdos(6, 255) & 255;

    if (!key) {
        if (escape_state && !svc_timer_active(0)) {
            escape_state = 0;
            return 27;
        }
        return 0;
    }
    if (key == 3 || key == 'q' || key == 'Q')
        return 'Q';
    skip_lf = after_return && key == '\n';
    after_return = key == '\r';
    if (skip_lf)
        return 0;
    if (escape_state == 2) {
        /* Consume CSI parameters and intermediates before its final byte. */
        if (key >= ' ' && key < '@')
            return 0;
        escape_state = 0;
        if (key == 'A') return KEY_UP;
        if (key == 'B') return KEY_DOWN;
        if (key == 'C') return KEY_RIGHT;
        if (key == 'D') return KEY_LEFT;
        return 0;
    }
    if (escape_state == 1) {
        escape_state = 0;
        if (key == '[' || key == 'O') {
            escape_state = 2;
            return 0;
        }
        /* Deliver the standalone Escape first and keep the key that followed it. */
        pending_key = key;
        return 27;
    }
    if (key == 27) {
        escape_state = 1;
        svc_start_timer(0, 120);
        return 0;
    }
    if (key == 5) return KEY_UP;
    if (key == 24) return KEY_DOWN;
    if (key == 19) return KEY_LEFT;
    if (key == 4) return KEY_RIGHT;
    if (key >= 'a' && key <= 'z')
        key -= 'a' - 'A';
    return key;
}

static void draw_win_panel(void)
{
    static const char *const lines[] = {
        "", "YOU WON!", "All 52 cards are home.", "",
        "N New Deal  U Undo  M Sound  Q Quit", ""
    };
    enum { TOP = 15, LEFT = 21, WIDTH = 38, LINE_COUNT = sizeof(lines) / sizeof(lines[0]) };

    cursor(TOP, LEFT);
    fputs(TIP_EDGE VT_GRAPHICS "l", stdout);
    for (int i = 0; i < WIDTH; i++)
        putchar('q');
    fputs("k" VT_ASCII, stdout);
    for (int row = 0; row < LINE_COUNT; row++) {
        int length = strlen(lines[row]);
        int indent = (WIDTH - length) / 2;

        cursor(TOP + 1 + row, LEFT);
        fputs(VT_GRAPHICS "x" VT_ASCII, stdout);
        for (int i = 0; i < indent; i++)
            putchar(' ');
        fputs(lines[row], stdout);
        for (int i = indent + length; i < WIDTH; i++)
            putchar(' ');
        fputs(VT_GRAPHICS "x" VT_ASCII, stdout);
    }
    cursor(TOP + 1 + LINE_COUNT, LEFT);
    fputs(VT_GRAPHICS "m", stdout);
    for (int i = 0; i < WIDTH; i++)
        putchar('q');
    fputs("j" VT_ASCII "\033[0m", stdout);
    fflush(stdout);
}

static inline bool win_choice(int key)
{
    return key == 'N' || key == 'U' || key == 'Q';
}

static int read_win_key(void)
{
    int key = read_key();

    if (key == 'M') {
        toggle_sound();
        draw_sound_status();
        fflush(stdout);
        return 0;
    }
    return key;
}

static int celebrate_win(void)
{
    int key;
    bool skip = false;

    /* Timer 0 belongs to the escape-sequence reader. */
    for (int s = 0; s < 4; s++) {
        int row = s == 0 || s == 3 ? 10 : 9;

        draw_full_card(row, 26 + s * 7, home_card(s, RANKS), false, NO_TIP_MARK, 'q');
        fflush(stdout);
        if (skip)
            continue;
        svc_start_timer(1, 145);
        while (svc_timer_active(1)) {
            key = read_win_key();
            if (win_choice(key))
                return key;
            if (key) {
                skip = true;
                break;
            }
        }
    }
    draw_win_panel();
    do {
        key = read_win_key();
    } while (!win_choice(key));
    return key;
}

static void pick_or_place(void)
{
    if (held.pile >= 0) {
        if (held.pile == focus.pile) {
            focus.index = held.index;
            held.pile = -1;
            message = "Selection cleared.";
        } else {
            move_cards(&held, focus.pile);
        }
    } else if (focus.pile == STOCK) {
        draw_stock();
    } else if (picked_card(&focus) != EMPTY) {
        held.pile = focus.pile;
        held.index = focus.index;
        if (held.pile == tip.pile && held.index == tip.index)
            describe_tip(true);
        else
            message = "Press a column number or C/D/H/S to place, or use arrows and Space.";
        card_tick(523);
    } else {
        message = focus.pile == WASTE ? "The waste is empty." : "Select a face-up card first.";
    }
}

static void move_focus(int key)
{
    int pile = focus.pile;
    bool upper = pile >= COLS;

    if (key == KEY_LEFT || key == KEY_RIGHT) {
        int step = key == KEY_LEFT ? -1 : 1;
        int column = (pile_column(pile) + step + COLS) % COLS;

        if (upper && column == 2)
            column += step;
        focus_on(upper ? upper_pile(column) : column);
    } else if (upper) {
        if (key == KEY_DOWN)
            focus_on(pile_column(pile));
    } else if (key == KEY_UP) {
        if (held.pile < 0 && focus.index > deal.columns[pile].hidden)
            focus.index--;
        else
            focus_on(upper_pile(pile));
    } else if (held.pile < 0 && focus.index + 1 < deal.columns[pile].size) {
        focus.index++;
    }
}

static inline int shortcut_pile(int key)
{
    if (key >= '1' && key <= '7')
        return key - '1';
    if (key >= 'A' && key <= 'Z') {
        const char *letter = strchr(suits, key);

        if (letter)
            return HOME + (int)(letter - suits);
    }
    return -1;
}

static bool handle_key(int key)
{
    if (key == 'T') {
        clear_tip();
        find_tip();
        if (tip.pile >= 0 || tip_draw) {
            held.pile = -1;
            focus_on(tip_draw ? STOCK : tip.pile);
            card_tick(698);
        }
        return true;
    }
    int pile = shortcut_pile(key);
    if (pile >= 0) {
        if (focus.pile != pile)
            focus_on(pile);
        pick_or_place();
    } else if (key == 'W') {
        focus_on(WASTE);
        if (held.pile < 0 || held.pile == WASTE)
            pick_or_place();
    } else if (key == 'A') {
        focus_on(focus.pile >= HOME && focus.pile + 1 < PILES ? focus.pile + 1 : HOME);
    } else if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN) {
        move_focus(key);
    } else if (key == ' ' || key == '\r' || key == '\n') {
        pick_or_place();
    } else if (key == 'R') {
        draw_stock();
    } else if (key == 'U') {
        undo_action();
    } else if (key == 'N') {
        new_deal();
    } else if (key == 'M') {
        toggle_sound();
    } else if (key == 27) {
        clear_tip();
        held.pile = -1;
        message = "Selection cleared.";
    } else {
        return false;
    }
    return true;
}

int main(void)
{
    int key;

    setvbuf(stdout, console_buffer, _IOFBF, sizeof(console_buffer));
    sound_available = snd_init() != 0;
    sound_enabled = sound_available;
    seed_shuffle();
    new_deal();
    draw_frame();
    draw_board();
    for (;;) {
        bool won = home_total() == CARDS;

        key = won ? celebrate_win() : read_key();
        if ((won || key == 'Q') && sound_enabled)
            snd_stop();
        if (key == 'Q')
            break;
        if (key && handle_key(key)) {
            if (won)
                draw_frame();
            draw_board();
        }
    }
    cursor(30, 1);
    fputs(VT_ASCII "\033[0m\033[2K\033[?25h\r\n", stdout);
    fflush(stdout);
    return 0;
}
