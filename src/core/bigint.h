/*
 * XJS Engine
 * src/core/bigint.h    2026-12-30
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

#ifndef XJS_CORE_BIGINT_H
#define XJS_CORE_BIGINT_H

struct BigDigits {
    uint32_t *words;
    uint32_t len;
    uint32_t cap;
    bool neg;
    uint32_t small; // stable backing for a borrowed immediate
};

XJS_LOCAL void big_release(BigDigits *self, XjsMem *mem);
XJS_LOCAL uint64_t big_low64(const BigDigits *self);
XJS_LOCAL bool big_set_u64(BigDigits *self, XjsMem *mem, uint64_t value, bool negative);
XJS_LOCAL bool big_parse(BigDigits *self, XjsMem *mem, const uint8_t *s, uint32_t n, bool literal);
XJS_LOCAL bool big_from_number(BigDigits *self, XjsMem *mem, double d);
XJS_LOCAL int32_t big_compare(const BigDigits *self, const BigDigits *other);
XJS_LOCAL bool big_add(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, bool subtract);
XJS_LOCAL bool big_multiply(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b);
XJS_LOCAL bool big_divide(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, bool modulo);
XJS_LOCAL bool big_power(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b);
XJS_LOCAL bool big_shift(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, bool left);
XJS_LOCAL bool big_narrow(BigDigits *self, XjsMem *mem, const BigDigits *a, uint32_t bits, bool signed_result);
XJS_LOCAL bool big_bitwise(BigDigits *self, XjsMem *mem, const BigDigits *a, const BigDigits *b, uint8_t op);
XJS_LOCAL uint32_t big_format(const BigDigits *self, XjsMem *mem, uint32_t base, uint8_t *out);

#endif
