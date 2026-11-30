#include <assert.h>

#define main solitair_main
#include "../solitair.c"
#undef main

static const unsigned char *keys;

/* Host stubs for game rules and the terminal input decoder. */
int bdos(int function, int value)
{
    assert(function == 6 && value == 255);
    return keys && *keys ? *keys++ : 0;
}

int svc_error_output(int enabled)
{
    return enabled;
}

int svc_operation_send(int group, int operation, const void *request, int length,
                       void *response, int capacity)
{
    (void)group;
    (void)operation;
    (void)request;
    (void)length;
    (void)response;
    (void)capacity;
    return -5;
}

int svc_access_stopwatch(int id, int operation, void *response)
{
    (void)id;
    (void)operation;
    memset(response, 0, 4);
    return 4;
}

int svc_timer_active(int id)
{
    (void)id;
    return 0;
}

int svc_start_timer(int id, unsigned duration)
{
    (void)id;
    (void)duration;
    return 0;
}

static void reset_fixture(void)
{
    memset(&deal, 0, sizeof(deal));
    memset(position_history, 0, sizeof(position_history));
    positions_seen = 0;
    undo_next = 0;
    undo_count = 0;
    held.pile = -1;
    clear_tip();
}

static void set_column(int column, int hidden, const char *cards)
{
    static const char rank_codes[] = "A23456789TJQK";
    struct Column *col = &deal.columns[column];

    col->hidden = hidden;
    while (*cards) {
        int r = strchr(rank_codes, cards[0]) - rank_codes + 1;
        int s = strchr(suits, cards[1]) - suits;
        col->cards[col->size++] = home_card(s, r);
        cards += 2;
    }
}

static void run_transfer_cycle(void)
{
    reset_fixture();
    /* Visible layout from the reported 6C–3H cycle. The six unseen cards
       belong to column 7. Their order does not affect the current moves. */
    deal.home[0] = 3;
    deal.home[1] = 1;
    deal.home[3] = 2;
    deal.waste_size = 1;
    deal.waste[0] = home_card(2, 2);
    set_column(0, 0, "KHQCJHTS9D8S7H6C5D4S3H");
    set_column(1, 0, "KCQHJSTH9C8D7S6H5C");
    set_column(4, 0, "KSQDJCTD9S8H7C6D5S");
    set_column(5, 0, "KDQSJDTC9H8C7D");
    set_column(6, 6, "2D3S4D4H6SAH5H4C3D");
    remember_position();

    struct Deal initial = deal;
    assert(handle_key('T'));
    assert(tip.pile == 0 && tip.index == 7 && tip_target == 5);
    assert(handle_key(' ') && handle_key('6') && handle_key(' '));
    assert(deal.columns[0].size == 7 && deal.columns[5].size == 11);
    assert(positions_seen == 2);

    /* The reverse is legal, but it returns to the initial position. */
    const struct Pick reverse = {5, 7};
    assert(legal_move(&reverse, 0));
    struct Deal trial = deal;
    apply_move(&trial, &reverse, 0, picked_card(&reverse));
    assert(position_hash(&trial) == position_hash(&initial));

    assert(handle_key('T'));
    assert(!(tip.pile == 5 && tip.index == 7 && tip_target == 0));
    if (tip.pile >= 0) {
        trial = deal;
        assert(legal_move(&tip, tip_target));
        apply_move(&trial, &tip, tip_target, picked_card(&tip));
        assert(!position_seen(&trial));
    }

    assert(handle_key('U'));
    assert(!memcmp(&deal, &initial, sizeof(deal)));
    assert(positions_seen == 2);
    assert(handle_key('T'));
    assert(!(tip.pile == 0 && tip.index == 7 && tip_target == 5));
}

static void empty_column_symmetry(void)
{
    reset_fixture();
    set_column(0, 0, "KSQHJCTD");
    remember_position();
    assert(handle_key('T') && tip.pile < 0);
    assert(strstr(message, "no new move"));

    const struct Pick king = {0, 0};
    move_cards(&king, 3);
    assert(deal.columns[3].size == 4);
    assert(positions_seen == 1);
}

static void stock_cycle(void)
{
    reset_fixture();
    /* The ace is buried. A tip can draw a new card, but cannot recommend
       recycling after the stock has returned to a known configuration. */
    deal.stock_size = 2;
    deal.stock[0] = home_card(1, 1);
    deal.stock[1] = home_card(3, 9);
    remember_position();
    assert(handle_key('T') && tip_draw);
    assert(handle_key(' ') && deal.waste_size == 1);
    assert(handle_key('T') && tip_draw);
    assert(handle_key(' ') && deal.waste_size == 2);
    assert(positions_seen == 3);

    /* Use a manual move in the fixture to confirm the recycle returns to
       the same fingerprint. Stock order and the waste boundary both count. */
    struct Deal trial = deal;
    apply_draw(&trial);
    assert(position_seen(&trial));
    assert(handle_key('D') && deal.stock_size == 2);
    assert(positions_seen == 3);
    assert(handle_key('T') && tip.pile < 0 && !tip_draw);
}

static void foundation_cycle(void)
{
    reset_fixture();
    deal.home[1] = 4;
    set_column(0, 0, "5C");
    remember_position();
    assert(handle_key('T') && tip.pile == HOME + 1 && tip_target == 0);
    assert(handle_key(' ') && handle_key('1') && handle_key(' '));
    assert(deal.home[1] == 3 && deal.columns[0].size == 2);
    assert(handle_key('T') && tip.pile < 0 && !tip_draw);

    /* A player can still choose to put the card straight back. */
    assert(handle_key('F') && deal.home[1] == 4);
    assert(positions_seen == 2);
}

static void reveal_setup(void)
{
    reset_fixture();
    /* Pulling 7D onto 8S lets the 6C move and expose its hidden card.
       A quick waste move (5C onto 6H) is already available. */
    set_column(0, 1, "2H6C");
    set_column(1, 0, "8S");
    set_column(2, 0, "6H");
    deal.home[1] = 7;
    deal.waste[0] = home_card(0, 5);
    deal.waste_size = 1;
    remember_position();
    assert(handle_key('T') && tip.pile == HOME + 1 && tip_target == 1);
    assert(handle_key(' ') && handle_key('2') && handle_key(' '));
    assert(handle_key('T') && tip.pile == 0 && tip_target == 1);
    assert(handle_key(' ') && handle_key('2') && handle_key(' '));
    assert(!deal.columns[0].hidden && deal.columns[0].size == 1);
    assert(handle_key('U') && deal.columns[0].hidden == 1 && focus.pile == 0);
    assert(handle_key('U') && deal.home[1] == 7 && focus.pile == HOME + 1);
}

static void draw_order(void)
{
    /* Draw the ace when it is next. Free the column when the ace is farther away. */
    for (int ace_at = 0; ace_at < 2; ace_at++) {
        reset_fixture();
        set_column(0, 0, "KD");
        set_column(1, 0, "QC");
        deal.stock_size = 2;
        deal.stock[ace_at] = home_card(2, 1);
        deal.stock[1 - ace_at] = home_card(3, 3);
        remember_position();
        assert(handle_key('T'));
        if (ace_at == 1)
            assert(tip_draw && focus.pile == STOCK);
        else
            assert(tip.pile == 1 && tip_target == 0 && !tip_draw);
    }
}

static void undo_limit_and_failed_actions(void)
{
    reset_fixture();
    deal.stock_size = STOCK_SIZE;
    for (int i = 0; i < STOCK_SIZE; i++)
        deal.stock[i] = i;
    for (int i = 0; i < UNDO_LIMIT + 2; i++)
        assert(handle_key('D'));
    assert(undo_count == UNDO_LIMIT);
    for (int i = 0; i < UNDO_LIMIT; i++)
        assert(handle_key('U'));
    assert(deal.stock_size == STOCK_SIZE - 2 && deal.waste_size == 2);
    assert(deal.waste[1] == STOCK_SIZE - 2);
    assert(!undo_count && handle_key('U') && strstr(message, "no action"));

    reset_fixture();
    set_column(0, 0, "QD");
    focus_on(0);
    assert(handle_key(' ') && held.pile == 0);
    assert(handle_key('2') && handle_key(' ') && held.pile == 0);
    assert(!undo_count && strstr(message, "blocked"));
    assert(handle_key('D') && held.pile == 0 && !undo_count);
    assert(handle_key('U') && held.pile == 0);
}

static void input_sequences(void)
{
    keys = (const unsigned char *)"\r\n \n\033[1;5D\033[5~\033t";
    assert(read_key() == '\r');
    assert(read_key() == 0);
    assert(read_key() == ' ' && read_key() == '\n');
    for (int i = 0; i < 5; i++)
        assert(read_key() == 0);
    assert(read_key() == KEY_LEFT);
    for (int i = 0; i < 4; i++)
        assert(read_key() == 0);
    assert(read_key() == 0 && read_key() == 27 && read_key() == 'T');
}

int main(void)
{
    run_transfer_cycle();
    empty_column_symmetry();
    stock_cycle();
    foundation_cycle();
    reveal_setup();
    draw_order();
    undo_limit_and_failed_actions();
    input_sequences();
    shuffle_state = 1;
    assert(handle_key('N') && positions_seen == 1 && position_seen(&deal));
    puts("Solitaire tips, undo, and input regression checks passed.");
    return 0;
}
