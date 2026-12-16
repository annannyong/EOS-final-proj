#include "congestion.h"
#include <assert.h>

int main(void)
{
    assert(congestion_threshold(49.99, 50, 80) == GREEN);
    assert(congestion_threshold(50, 50, 80) == YELLOW);
    assert(congestion_threshold(79.99, 50, 80) == YELLOW);
    assert(congestion_threshold(80, 50, 80) == RED);
    struct congestion led = {0};
#define UPDATE(queue, crisis, t) congestion_update(&led, congestion_threshold(queue, 5, 10), crisis, t, 3000, 5000)
    UPDATE(0, false, 0);
    UPDATE(4, false, 10);
    assert(led.level == GREEN);
    UPDATE(5, false, 100);
    UPDATE(9, false, 3099);
    assert(led.level == GREEN);
    UPDATE(9, false, 3100);
    assert(led.level == YELLOW && led.changed == 3100);
    UPDATE(10, false, 4000);
    UPDATE(10, false, 6999);
    assert(led.level == YELLOW);
    UPDATE(10, false, 7000);
    assert(led.level == RED);
    UPDATE(4, false, 7100);
    UPDATE(4, false, 12099);
    assert(led.level == RED);
    UPDATE(4, false, 12100);
    assert(led.level == GREEN);
    UPDATE(0, true, 12100);
    assert(led.level == RED && led.changed == 12100);
    UPDATE(0, false, 12100);
    UPDATE(0, false, 12100);
    assert(led.level == RED);
    UPDATE(0, false, 17100);
    assert(led.level == GREEN);
}
