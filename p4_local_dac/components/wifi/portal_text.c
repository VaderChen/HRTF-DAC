#include "portal_text.h"

#include <string.h>

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool portal_form_get(const char *body, const char *key, char *out, size_t cap)
{
    const size_t klen = strlen(key);
    const char *p = body;
    while (strncmp(p, key, klen) != 0 || p[klen] != '=') {
        p = strchr(p, '&');
        if (p == NULL) {
            return false;
        }
        p++;
    }
    size_t n = 0;
    for (p += klen + 1U; *p != '\0' && *p != '&'; p++) {
        char c = *p;
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            const int hi = hex(p[1]), lo = hi < 0 ? -1 : hex(p[2]);
            if (lo < 0 || (hi | lo) == 0) {
                return false;
            }
            c = (char)(hi * 16 + lo);
            p += 2;
        }
        if (n + 1U >= cap) {
            return false;
        }
        out[n++] = c;
    }
    out[n] = '\0';
    return true;
}

void portal_html_escape(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; *in != '\0'; in++) {
        char one[2] = { *in, '\0' };
        const char *s = one;
        switch (*in) {
            case '&':  s = "&amp;";  break;
            case '<':  s = "&lt;";   break;
            case '>':  s = "&gt;";   break;
            case '"':  s = "&quot;"; break;
            case '\'': s = "&#39;";  break;
            default: break;
        }
        const size_t m = strlen(s);
        if (n + m + 1U > cap) {
            break;
        }
        memcpy(out + n, s, m);
        n += m;
    }
    if (cap > 0U) {
        out[n] = '\0';
    }
}

bool portal_wifi_valid(const char *ssid, const char *pass)
{
    const size_t s = strlen(ssid), p = strlen(pass);
    if (s < 1U || s > 32U || (p != 0U && p < 8U) || p > 64U) {
        return false;
    }
    for (size_t i = 0; p == 64U && i < p; i++) {
        if (hex(pass[i]) < 0) {
            return false;
        }
    }
    return true;
}
