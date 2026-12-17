#include "core/quadrature.h"
#include "test.h"

static int feed(quad_t *q, const uint8_t *seq, int n) {
  int sum = 0;
  for (int i = 0; i < n; i++) {
    sum += quad_update(q, seq[i]);
  }
  return sum;
}

int main(void) {
  quad_t q;
  // One full cycle per detent, rest at 00
  const uint8_t cw[] = {1, 3, 2, 0};
  const uint8_t ccw[] = {2, 3, 1, 0};
  quad_init(&q, 0);
  CHECK_EQ_INT(feed(&q, cw, 4), 1);
  CHECK_EQ_INT(feed(&q, cw, 4), 1);
  CHECK_EQ_INT(feed(&q, ccw, 4), -1);

  // Repeated samples of the same state change nothing
  const uint8_t slow[] = {1, 1, 1, 3, 3, 2, 2, 2, 0, 0};
  CHECK_EQ_INT(feed(&q, slow, 10), 1);

  // Bounce on the first contact: 0 1 0 1 0 1 3 2 0 is still one detent
  const uint8_t bounce[] = {1, 0, 1, 0, 1, 3, 2, 0};
  CHECK_EQ_INT(feed(&q, bounce, 8), 1);

  // Turned half way and back: no detent
  const uint8_t back[] = {1, 3, 1, 0};
  CHECK_EQ_INT(feed(&q, back, 4), 0);

  // Missed sample (00 -> 11 is invalid, counts 0), then completed: still counts
  const uint8_t missed[] = {3, 2, 0};
  CHECK_EQ_INT(feed(&q, missed, 3), 1);

  // Rest at 11 (pull-ups)
  quad_init(&q, 3);
  const uint8_t cw11[] = {2, 0, 1, 3};
  CHECK_EQ_INT(feed(&q, cw11, 4), 1);
  CHECK_EQ_INT(q.acc, 0);

  // Fast turn: 10 detents
  quad_init(&q, 0);
  int sum = 0;
  for (int i = 0; i < 10; i++) {
    sum += feed(&q, cw, 4);
  }
  CHECK_EQ_INT(sum, 10);

  return TEST_RESULT();
}
