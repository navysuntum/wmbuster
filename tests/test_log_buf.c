/* Host-side tests for the SD log's write buffer (src/app/log_buf.c): what
 * reaches the card, in how many writes, and what happens on an error. */

#include "../src/app/log_buf.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(const char* name, int ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if(!ok) failures++;
}

/* A card: takes `room` more bytes, then fails. */
typedef struct {
    char   data[8192];
    size_t len;
    size_t room;
    int    writes;
} Card;

static size_t card_write(void* ctx, const char* data, size_t len) {
    Card* c = ctx;
    c->writes++;
    size_t n = len < c->room ? len : c->room;
    memcpy(c->data + c->len, data, n);
    c->len += n;
    c->room -= n;
    return n;
}

static Card s_card;
static LogBuf s_buf;
static char s_src[4096]; /* no newlines, no period that matches the buffer */

static void reset(size_t room) {
    memset(&s_card, 0, sizeof(s_card));
    s_card.room = room;
    log_buf_init(&s_buf, card_write, &s_card);
}

static void record(size_t from, size_t len, uint32_t now) {
    log_buf_begin(&s_buf);
    /* In uneven pieces, as the logger does. */
    for(size_t i = 0, n = 1; i < len; i += n, n = n % 61 + 7) {
        if(n > len - i) n = len - i;
        log_buf_put(&s_buf, s_src + from + i, n, now);
    }
}

static int card_is(size_t from, size_t len) {
    return s_card.len == len && memcmp(s_card.data, s_src + from, len) == 0;
}

static void test_chunks(void) {
    reset(8192);
    record(0, LOG_BUF_SIZE - 1, 0);
    check("a chunk that is not full stays in RAM", s_card.writes == 0);
    log_buf_begin(&s_buf);
    log_buf_put(&s_buf, s_src + LOG_BUF_SIZE - 1, 1, 0);
    check("exact fill is written in one call",
          s_card.writes == 1 && card_is(0, LOG_BUF_SIZE) && s_buf.len == 0);
    log_buf_tick(&s_buf, 1000000);
    check("nothing left to write after an exact fill", s_card.writes == 1);

    reset(8192);
    record(0, 400, 0);
    record(400, 400, 0);
    check("overflow writes one full chunk", s_card.writes == 1 && card_is(0, LOG_BUF_SIZE));
    check("flush writes the rest", log_buf_flush(&s_buf, 0) && card_is(0, 800));

    reset(8192);
    record(0, 100, 0);
    record(100, 1500, 0);
    log_buf_flush(&s_buf, 0);
    check("a record longer than the buffer is whole", card_is(0, 1600) && s_card.writes == 4);
    log_buf_flush(&s_buf, 0);
    check("flush of an empty buffer writes nothing", s_card.writes == 4);

    reset(8192);
    log_buf_begin(&s_buf);
    log_buf_put(&s_buf, s_src, 2000, 0);
    log_buf_flush(&s_buf, 0);
    check("one piece longer than the buffer is whole", card_is(0, 2000));
}

static void test_timer(void) {
    uint32_t t = UINT32_MAX - 3000; /* the tick wraps on the way */
    reset(8192);
    log_buf_tick(&s_buf, t);
    check("tick on an empty buffer writes nothing", s_card.writes == 0);
    record(0, 50, t);
    record(50, 50, t + 6000);
    log_buf_tick(&s_buf, t + LOG_BUF_FLUSH_MS - 1);
    check("not written before 10 s", s_card.writes == 0);
    log_buf_tick(&s_buf, t + LOG_BUF_FLUSH_MS);
    check("written 10 s after the oldest record", s_card.writes == 1 && card_is(0, 100));
    record(100, 50, t + 30000);
    log_buf_tick(&s_buf, t + 30500);
    check("a new record waits its own 10 s", s_card.writes == 1);
}

static void test_errors(void) {
    /* No card: one try, then only the tick tries again. */
    reset(0);
    record(0, 300, 0);
    record(300, 300, 0);
    check("a failed write is tried once", s_card.writes == 1);
    check("the record that did not fit is dropped whole", s_buf.len == 300);
    record(600, 100, 0);
    for(int i = 0; i < 50; i++) record(1000, 300, 0);
    check("no further tries and no growth while it fails",
          s_card.writes == 1 && s_buf.len == 400);
    log_buf_tick(&s_buf, LOG_BUF_FLUSH_MS - 1);
    check("no retry before 10 s", s_card.writes == 1);
    log_buf_tick(&s_buf, LOG_BUF_FLUSH_MS);
    check("one retry after 10 s", s_card.writes == 2 && s_buf.len == 400);
    s_card.room = 8192;
    log_buf_tick(&s_buf, 2 * LOG_BUF_FLUSH_MS);
    check("the kept records are written once the card works",
          s_card.len == 400 && !memcmp(s_card.data, s_src, 300) &&
              !memcmp(s_card.data + 300, s_src + 600, 100));
    record(0, 600, 0);
    check("logging goes on after an error", s_card.len == 400 + LOG_BUF_SIZE);

    /* A long record alone in the buffer, no card. */
    reset(0);
    record(0, 1500, 0);
    check("a long record is dropped whole", s_buf.len == 0 && s_card.writes == 1);
    s_card.room = 8192;
    log_buf_tick(&s_buf, LOG_BUF_FLUSH_MS);
    record(0, LOG_BUF_SIZE, LOG_BUF_FLUSH_MS);
    check("and the next one is logged", card_is(0, LOG_BUF_SIZE));

    /* The card fills up in the middle of a record. */
    reset(700);
    record(0, 1500, 0);
    s_card.room = 8192;
    log_buf_tick(&s_buf, LOG_BUF_FLUSH_MS);
    record(2000, 10, LOG_BUF_FLUSH_MS);
    log_buf_flush(&s_buf, LOG_BUF_FLUSH_MS);
    size_t cut = s_card.len - 11;
    check("a record partly on the card is cut and ends its line",
          cut >= 700 && cut < 1500 && !memcmp(s_card.data, s_src, cut) &&
              s_card.data[cut] == '\n' && !memcmp(s_card.data + cut + 1, s_src + 2000, 10));

    reset(0);
    record(0, 20, 0);
    check("flush on stop reports the loss", !log_buf_flush(&s_buf, 0) && s_card.writes == 1);
}

int main(void) {
    for(size_t i = 0; i < sizeof(s_src); i++) s_src[i] = (char)('0' + (i * 7 + i / 75) % 75);
    test_chunks();
    test_timer();
    test_errors();
    if(failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("all log buffer tests passed\n");
    return 0;
}
