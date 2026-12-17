/*
 * test_queue.c - FIFO job-id queue (M2).
 */
#include <stdio.h>

#include "queue.h"

static int failures = 0;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,    \
                    #cond);                                            \
            failures++;                                                \
        }                                                              \
    } while (0)

static void test_empty_pop(void)
{
    uint32_t id = 99;

    queue_init();
    CHECK(queue_count() == 0);
    CHECK(queue_pop_front(&id) == -1);
    CHECK(id == 99);
    CHECK(queue_peek(0) == 0);
}

static void test_fifo_order(void)
{
    uint32_t id;

    queue_init();
    CHECK(queue_push_back(1) == 0);
    CHECK(queue_push_back(2) == 0);
    CHECK(queue_push_back(3) == 0);
    CHECK(queue_count() == 3);
    CHECK(queue_peek(0) == 1);
    CHECK(queue_peek(1) == 2);
    CHECK(queue_peek(2) == 3);

    CHECK(queue_pop_front(&id) == 0 && id == 1);
    CHECK(queue_pop_front(&id) == 0 && id == 2);
    CHECK(queue_pop_front(&id) == 0 && id == 3);
    CHECK(queue_count() == 0);
}

static void test_push_front(void)
{
    uint32_t id;

    queue_init();
    CHECK(queue_push_back(10) == 0);
    CHECK(queue_push_back(20) == 0);
    CHECK(queue_push_front(5) == 0);
    CHECK(queue_peek(0) == 5);
    CHECK(queue_pop_front(&id) == 0 && id == 5);
    CHECK(queue_pop_front(&id) == 0 && id == 10);
    CHECK(queue_pop_front(&id) == 0 && id == 20);
}

static void test_remove_middle(void)
{
    uint32_t id;

    queue_init();
    CHECK(queue_push_back(1) == 0);
    CHECK(queue_push_back(2) == 0);
    CHECK(queue_push_back(3) == 0);
    CHECK(queue_remove(2) == 0);
    CHECK(queue_contains(2) == 0);
    CHECK(queue_count() == 2);
    CHECK(queue_pop_front(&id) == 0 && id == 1);
    CHECK(queue_pop_front(&id) == 0 && id == 3);
    CHECK(queue_remove(99) == -1);
}

static void test_reject_zero_and_dup(void)
{
    queue_init();
    CHECK(queue_push_back(0) == -1);
    CHECK(queue_push_front(0) == -1);
    CHECK(queue_push_back(7) == 0);
    CHECK(queue_push_back(7) == -1);
    CHECK(queue_push_front(7) == -1);
    CHECK(queue_contains(0) == 0);
}

static void test_fill_and_wrap(void)
{
    uint32_t i;
    uint32_t id;

    queue_init();
    for (i = 1; i <= MAX_JOBS; i++)
        CHECK(queue_push_back(i) == 0);
    CHECK(queue_count() == (int)MAX_JOBS);
    CHECK(queue_push_back(MAX_JOBS + 1) == -1);
    CHECK(queue_push_front(MAX_JOBS + 1) == -1);

    /* Drain half, then refill to force head/tail wrap. */
    for (i = 0; i < MAX_JOBS / 2; i++)
        CHECK(queue_pop_front(&id) == 0);
    for (i = 1; i <= MAX_JOBS / 2; i++)
        CHECK(queue_push_back(1000 + i) == 0);
    CHECK(queue_count() == (int)MAX_JOBS);
    CHECK(queue_peek(0) == MAX_JOBS / 2 + 1);
}

static void test_init_clears(void)
{
    queue_init();
    CHECK(queue_push_back(1) == 0);
    CHECK(queue_push_back(2) == 0);
    queue_init();
    CHECK(queue_count() == 0);
    CHECK(queue_contains(1) == 0);
    CHECK(queue_peek(0) == 0);
}

static void test_remove_head_tail_after_wrap(void)
{
    uint32_t i;
    uint32_t id;

    queue_init();
    for (i = 1; i <= 8; i++)
        CHECK(queue_push_back(i) == 0);
    for (i = 0; i < 5; i++)
        CHECK(queue_pop_front(&id) == 0);
    for (i = 100; i <= 104; i++)
        CHECK(queue_push_back(i) == 0); /* wrapped fill: 6,7,8,100..104 */

    CHECK(queue_remove(6) == 0);   /* head after wrap */
    CHECK(queue_remove(104) == 0); /* tail */
    CHECK(queue_peek(0) == 7);
    CHECK(queue_push_front(1) == 0); /* push_front across wrap seam */
    CHECK(queue_peek(0) == 1);
    CHECK(queue_pop_front(&id) == 0 && id == 1);
    CHECK(queue_pop_front(&id) == 0 && id == 7);
}

int main(void)
{
    test_empty_pop();
    test_fifo_order();
    test_push_front();
    test_remove_middle();
    test_reject_zero_and_dup();
    test_fill_and_wrap();
    test_init_clears();
    test_remove_head_tail_after_wrap();

    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    return 0;
}
