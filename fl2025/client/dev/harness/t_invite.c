// Offline test of the invite taken from the clipboard and of the ticket read from dumbpipe.
// build.bat, then t_invite.exe: prints OK.
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include "../../launcher/easyhost.h"

#define T L"abcdefghij0123456789abcdefghij0123456789xy"
#define K L"abcdefghijklmnopqrstuvwxyz234567abcdefghijklmnopqrst"      // a 52 character key

int main(void) {
    wchar_t t[TICKET_MAX], p[64];
    int ok = parse_invite(L"hey\n" INVITE_TAG L"\r\n" T L"\r\npassword: ab12cd", t, TICKET_MAX, p, 64)
          && !wcscmp(t, T) && !wcscmp(p, L"ab12cd")
          && !parse_invite(T L"\npassword: x", t, TICKET_MAX, p, 64)                       // no tag
          && !parse_invite(INVITE_TAG L"\nshort\npassword: x", t, TICKET_MAX, p, 64)
          && !parse_invite(INVITE_TAG L"\n" T L"&calc\npassword: x", t, TICKET_MAX, p, 64) // never onto a command line
          && !parse_invite(INVITE_TAG L"\n--addr " T L"\npassword: x", t, TICKET_MAX, p, 64)
          && !parse_invite(INVITE_TAG L"\n" T L"\n", t, TICKET_MAX, p, 64)
          && find_ticket("To connect, use e.g.:\ndumbpipe connect-tcp abcdefghij0123456789abcdefghij0123456789xy\n", t, TICKET_MAX)
          && !wcscmp(t, T)
          && !find_ticket("dumbpipe connect-tcp abcdefghij0123456789abcdefghij0123456789xy", t, TICKET_MAX)   // half a line
          && !find_ticket("using secret key abcdefghij0123456789abcdefghij0123456789xy\n", t, TICKET_MAX);
    // the one-line code
    {
        wchar_t from[FLIM_NAME_MAX + 1];
        ok = ok && parse_invite(L"join " CODE_TAG K L":ab12cd:nova%20two\r\n", t, TICKET_MAX, p, 64)
                && !wcscmp(t, L"endpointa" K L"aa") && !wcscmp(p, L"ab12cd");
        invite_from(CODE_TAG K L":ab12cd:nova%20two thanks\r\n", from);
        ok = ok && !wcscmp(from, L"nova two");
        invite_from(CODE_TAG K L":ab12cd\r\nx:y", from);
        ok = ok && !from[0]
                && !parse_invite(CODE_TAG L"short:ab12cd:x", t, TICKET_MAX, p, 64)
                && !parse_invite(CODE_TAG K L"a:ab12cd:x", t, TICKET_MAX, p, 64)
                && !parse_invite(CODE_TAG K L"&calc:ab12cd", t, TICKET_MAX, p, 64)
                && !parse_invite(CODE_TAG K L"::x", t, TICKET_MAX, p, 64);
    }
    // the link: what the host copies is what a friend's app reads, spaces in the name included
    {
        wchar_t link[1024], from[FLIM_NAME_MAX + 1];
        invite_link(link, 1024, K, L"ab12cd", L"nova two");
        ok = ok && !wcscmp(link, LINK_TAG K L":ab12cd:nova%20two")
                && parse_invite(link, t, TICKET_MAX, p, 64) && !wcscmp(t, L"endpointa" K L"aa") && !wcscmp(p, L"ab12cd");
        invite_from(link, from);
        ok = ok && !wcscmp(from, L"nova two");
    }
    // saved friends: the name from the invite, and a name stays with the PC it was first saved for
    {
        Friend f[FRIEND_MAX];
        wchar_t from[FLIM_NAME_MAX + 1], pc[FRIEND_MAX + 2][80];
        int n = 0, i;
        for (i = 0; i < FRIEND_MAX + 2; i++) swprintf_s(pc[i], 80, L"endpoint%052d", i);
        invite_from(INVITE_TAG L"\r\n" T L"\r\npassword: a\r\nfrom: nova\r\n", from);
        ok = ok && !wcscmp(from, L"nova");
        invite_from(INVITE_TAG L"\r\n" T L"\r\npassword: a", from);
        ok = ok && !from[0];
        ok = ok && friend_put(f, &n, L"nova", pc[0], L"one", 0) && n == 1;
        ok = ok && friend_put(f, &n, L"nova", pc[0], L"two", 0) && n == 1 && !wcscmp(f[0].pw, L"two");   // same PC again
        ok = ok && !friend_put(f, &n, L"Nova", pc[1], L"x", 0) && n == 1 && !wcscmp(f[0].pw, L"two");    // someone else
        ok = ok && friend_put(f, &n, L"nova", pc[1], L"x", 1) && n == 1 && !wcscmp(f[0].ticket, pc[1]);
        for (i = 2; i < FRIEND_MAX + 2; i++) { wchar_t nm[8]; swprintf_s(nm, 8, L"f%d", i); ok = ok && friend_put(f, &n, nm, pc[i], L"p", 0); }
        ok = ok && n == FRIEND_MAX && !wcscmp(f[0].ticket, pc[FRIEND_MAX + 1]);                          // full: the oldest goes
        for (i = 0; i < n; i++) ok = ok && wcscmp(f[i].name, L"nova");
    }
    printf(ok ? "OK\n" : "FAIL\n");
    return !ok;
}
