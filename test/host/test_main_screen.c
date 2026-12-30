// The rule for what a Panel with both a shelf and a machine shows (main/main_screen.h).
#include "main_screen.h"
#include <stdio.h>
static int n, bad;
#define T(x) do { n++; if (!(x)) { bad++; printf("line %d: %s\n", __LINE__, #x); } } while (0)
int main(void)
{
    main_state_t s = {0};
    //              pick          shelf  need   busy   away
    T(main_is_shelf(&s, MAIN_AUTO, true, false, false, false));
    T(!main_is_shelf(&s, MAIN_AUTO, true, false, true, false));
    T(main_is_shelf(&s, MAIN_SHELF, true, false, true, false));         // a job does not move it
    T(!main_is_shelf(&s, MAIN_MACHINE, true, false, false, false));
    for (int p = 0; p < MAIN_N; p++) {
        T(!main_is_shelf(&s, (main_screen_t)p, true, true, false, false));   // a tool change or alarm always shows
        T(!main_is_shelf(&s, (main_screen_t)p, false, false, false, false)); // no shelf
    }
    s = (main_state_t){PEEK_MACHINE, false};
    T(!main_is_shelf(&s, MAIN_SHELF, true, false, false, false));       // the other one, by hand
    T(main_is_shelf(&s, MAIN_SHELF, true, false, false, true));         // and back when left alone
    T(main_is_shelf(&s, MAIN_SHELF, true, false, false, false));
    s = (main_state_t){PEEK_SHELF, false};
    T(main_is_shelf(&s, MAIN_MACHINE, true, false, true, false));
    T(!main_is_shelf(&s, MAIN_MACHINE, true, true, false, false));      // an alarm while looking at the shelf
    s.peek = PEEK_SHELF;
    T(main_is_shelf(&s, MAIN_MACHINE, true, true, false, false));       // the shelf can be had during it
    T(!main_is_shelf(&s, MAIN_MACHINE, true, true, false, true));       // until left alone: the alarm is still there
    printf("main screen: %d checks, %d failed\n", n, bad);
    return bad != 0;
}
