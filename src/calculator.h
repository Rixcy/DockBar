#pragma once
#include <cmath>
#include <cwchar>
#include <string>

// Spotlight's input is limited to 256 characters. Parse only arithmetic, never run the input as code.
struct Calculation {
    std::wstring answer;
    bool undefined = false;

    Calculation(const wchar_t* text, bool explicitMode) : p(text) {
        double n = expression(0);
        if (!valid || *p || (!explicitMode && !operation)) return; // leave plain numbers and partial matches to search
        if (!std::isfinite(n)) { undefined = true; return; }
        wchar_t formatted[48];
        std::swprintf(formatted, 48, L"%.15g", n == 0 ? 0.0 : n);
        answer = formatted;
    }

private:
    const wchar_t* p;
    bool valid = true, operation = false;

    void space() { while (*p == L' ' || *p == L'\t') ++p; }

    double expression(int level) {
        space();
        double v;
        if (*p == L'(') {
            ++p;
            v = expression(0);
            if (*p != L')') { valid = false; return 0; }
            ++p;
        } else if (*p == L'+' || *p == L'-' || *p == L'\u2212') {
            bool negative = *p++ != L'+';
            v = expression(2); // -2^2 is -(2^2)
            if (negative) v = -v;
        } else {
            if (!(*p >= L'0' && *p <= L'9') && *p != L'.') { valid = false; return 0; }
            wchar_t* end;
            v = std::wcstod(p, &end);
            if (p == end) { valid = false; return 0; }
            p = end;
        }
        space();
        if (*p == L'%') {
            operation = true;
            v /= 100;
            ++p;
            space();
        }
        while (valid) {
            wchar_t op = *p;
            bool of = op == L'o' && p[1] == L'f';
            int priority = op == L'+' || op == L'-' || op == L'\u2212' ? 1 :
                           op == L'*' || op == L'x' || op == L'\u00d7' || op == L'/' || op == L'\u00f7' || of ? 2 : op == L'^' ? 3 : 0;
            if (priority <= level) break;
            p += of ? 2 : 1;
            operation = true;
            double rhs = expression(op == L'^' ? priority - 1 : priority); // powers group right to left
            if (!std::isfinite(v) || !std::isfinite(rhs)) v = NAN;
            else if (op == L'^') v = std::pow(v, rhs);
            else if (op == L'+') v += rhs;
            else if (priority == 1) v -= rhs;
            else if (op == L'/' || op == L'\u00f7') v = rhs == 0 ? NAN : v / rhs;
            else v *= rhs;
        }
        return v;
    }
};
