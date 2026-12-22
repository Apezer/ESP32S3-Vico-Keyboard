#include "../src/input_feedback.h"
#include <cassert>

int main() {
    InputFeedback feedback;
    feedback.sample(0, 0, false, 0);
    assert(!feedback.front());
    feedback.sample(10, 0x81, true, -2);
    feedback.sample(40, 0, false, 0);
    assert(feedback.front()->keys == 0x81 && feedback.front()->knob == 1);
    assert(feedback.front()->delta == 254);
    feedback.sent();
    assert(feedback.front()->keys == 0 && !feedback.front()->knob);
    feedback.sent();
    feedback.sample(100, 1, false, 0);
    feedback.sent();
    feedback.sample(499, 1, false, 0);
    assert(!feedback.front());
    feedback.sample(500, 1, false, 0);
    assert(feedback.front()->keys == 1);
    feedback.reset();
    assert(!feedback.front());
    for (int i = 1; i <= 4; ++i) feedback.sample(600 + i, i, false, 0);
    feedback.sample(605, 0, false, 0);
    assert(feedback.front()->keys == 0);
}
