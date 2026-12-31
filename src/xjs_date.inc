/*
 * XJS Engine
 * src/xjs_date.inc    2026-12-28
 *  ______     __  __     ______     ______     __     __
 * /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
 * \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
 *  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
 *   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
 *
 * @link    : https://github.com/shezw/xjs
 * @author  : shezw
 * @email   : hello@shezw.com
 */

/* Included from xjs_stdlib.c. The ECMAScript calendar is proleptic
   Gregorian. Leave host time_t out of UTC arithmetic and normalization,
   including the two TimeClip endpoints. Only local offsets need libc. */
enum {
    DATE_YEAR, DATE_MONTH, DATE_DAY, DATE_HOUR, DATE_MINUTE, DATE_SECOND,
    DATE_MS, DATE_WEEKDAY, DATE_OFFSET, DATE_LEGACY, DATE_TIME, DATE_UTC = 16
};
enum { DATE_FULL, DATE_ONLY, DATE_CLOCK, DATE_RFC, DATE_ISO };

static const char *const date_days[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static const char *const date_months[] = {
    "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
};
static const int date_starts[] = {0,31,59,90,120,151,181,212,243,273,304,334};

static double date_clip(double ms) {
    return fabs(ms) <= 8640000000000000.0 ? trunc(ms) + 0.0 : NAN;
}

#if defined(XJS_ASTER_EMBED)
double xjs_aster_date_now(XjsVm *vm);
int    xjs_aster_date_offset(XjsVm *vm, double ms);

static double date_now(XjsVm *vm) {
    return xjs_aster_date_now(vm);
}
#else
static double date_now(XjsVm *vm) {
    (void)vm;
    struct timeval tv;
    if (gettimeofday(&tv, NULL)) return NAN;
    return (double)tv.tv_sec * 1000 + (double)(tv.tv_usec / 1000);
}
#endif

static double date_january(double year) {
    return 365 * (year - 1970) + floor((year - 1969) / 4) -
           floor((year - 1901) / 100) + floor((year - 1601) / 400);
}

static int date_start(int year, int month) {
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return date_starts[month] + (leap && month >= 2);
}

#if defined(XJS_ASTER_EMBED)
static int date_offset(XjsVm *vm, double ms) {
    return xjs_aster_date_offset(vm, ms);
}
#else
static int date_system_offset(double ms) {
    double secs = floor(ms / 1000);
    if (sizeof(time_t) < 8 && (secs < -2147483648.0 || secs > 2147483647.0)) {
        // On 32-bit time_t reuse a representable year with the same weekday
        // and leap status. UTC fields always use the original year.
        double day = floor(ms / 86400000);
        int y = 1970 + (int)floor(day / 365.2425);
        while (date_january(y) > day) --y;
        while (date_january(y + 1) <= day) ++y;
        for (int k = 2010; k >= 1983; --k) {
            if (date_start(y, 2) == date_start(k, 2) && fmod(date_january(y) - date_january(k), 7) == 0) {
                secs += (date_january(k) - date_january(y)) * 86400;
                break;
            }
        }
    }
    time_t t = (time_t)secs;
    struct tm local;
    if (!localtime_r(&t, &local)) return 0;
#if defined(__NEWLIB__) || defined(_WIN32)
    int ly = local.tm_year + 1900;
    double local_utc = (date_january(ly) + date_start(ly, local.tm_mon) + (local.tm_mday - 1)) * 86400.0 +
                       (double)local.tm_hour * 3600.0 + (double)local.tm_min * 60.0 + (double)local.tm_sec;
    return (int)(local_utc - (double)t);
#else
    return (int)local.tm_gmtoff;
#endif
}

/* Timestamp keys are exact seconds. Never extrapolate a cached offset
   across a transition. An explicit TZ change invalidates the table at
   once. Also refresh periodically if the OS changes the default zone. */
enum { DATE_CACHE_SIZE = 128 };
typedef struct {
    char zone[96];
    time_t checked;
    uint64_t seconds[DATE_CACHE_SIZE];
    int offsets[DATE_CACHE_SIZE];
} DateCache;

static int date_offset(XjsVm *vm, double ms) {
    DateCache *cache = xjs_date_cache(vm, sizeof(DateCache));
    const char *tz = getenv("TZ");
    if (!tz) tz = "";
    size_t len = strlen(tz);
    if (!cache || len >= sizeof cache->zone) return date_system_offset(ms);
    time_t now = time(NULL);
    if (strcmp(tz, cache->zone) || now < cache->checked || now - cache->checked >= 60) {
        memcpy(cache->zone, tz, len + 1);
        cache->checked = now;
        memset(cache->seconds, 0, sizeof cache->seconds);
    }
    uint64_t key = (uint64_t)(floor(ms / 1000) + 9000000000000.0);
    unsigned first = (unsigned)((key * UINT64_C(11400714819323198485)) >> 57);
    unsigned slot = first;
    for (int i = 0; i < 12; ++i) {
        slot = (first + (unsigned)i) & (DATE_CACHE_SIZE-1);
        if (cache->seconds[slot] == key) return cache->offsets[slot];
        if (!cache->seconds[slot]) break;
    }
    cache->seconds[slot] = key;
    cache->offsets[slot] = date_system_offset(ms);
    return cache->offsets[slot];
}
#endif

static double date_utc(XjsVm *vm, double wall) {
    if (!(fabs(wall) <= 8640000000000000.0 + 86400000)) return NAN;
    // A repeated wall time selects the earlier instant. A missing wall
    // time uses the offset from before the transition, moving it forward.
    int before = date_offset(vm, wall - 86400000);
    int after = date_offset(vm, wall + 86400000);
    double first = wall - before * 1000.0;
    if (before == after || date_offset(vm, first) == before) return first;
    double second = wall - after * 1000.0;
    return date_offset(vm, second) == after ? second : first;
}

static double date_make(XjsVm *vm, const double *v, bool local) {
    if (!isfinite(v[DATE_MONTH])) return NAN;
    double year = trunc(v[DATE_YEAR]) + floor(trunc(v[DATE_MONTH]) / 12);
    if (!(fabs(year) <= 1000000000)) return NAN;
    int month = (int)fmod(trunc(v[DATE_MONTH]), 12);
    if (month < 0) month += 12;
    double day = date_january(year) + date_start((int)year, month) + trunc(v[DATE_DAY]) - 1;
    // Each multiplication rounds before addition. FMA changes the result
    // when large components cancel to a representable timestamp.
    volatile double hours = trunc(v[DATE_HOUR]) * 3600000;
    volatile double minutes = trunc(v[DATE_MINUTE]) * 60000;
    volatile double seconds = trunc(v[DATE_SECOND]) * 1000;
    volatile double days = day * 86400000;
    double time = hours + minutes + seconds + trunc(v[DATE_MS]);
    double ms = days + time;
    return local ? date_utc(vm, ms) : ms;
}

static void date_fields(XjsVm *vm, double ms, bool local, double *v) {
    int offset = local ? date_offset(vm, ms) : 0;
    ms += offset * 1000.0;
    int day = (int)floor(ms / 86400000);
    int year = 1970 + (int)floor(day / 365.2425);
    while (date_january(year) > day) --year;
    while (date_january(year+1) <= day) ++year;
    int doy = day - (int)date_january(year);
    int month = 11;
    while (date_start(year, month) > doy) --month;
    int time = (int)(ms - day * 86400000.0);
    v[DATE_YEAR] = year;
    v[DATE_MONTH] = month;
    v[DATE_DAY] = doy - date_start(year, month) + 1;
    v[DATE_HOUR] = time / 3600000;
    v[DATE_MINUTE] = time / 60000 % 60;
    v[DATE_SECOND] = time / 1000 % 60;
    v[DATE_MS] = time % 1000;
    v[DATE_WEEKDAY] = ((day + 4) % 7 + 7) % 7;
    v[DATE_OFFSET] = -offset / 60.0;
}

static bool date_value(XjsVm *vm, XjsVal obj, double *ms) {
    uint8_t kind;
    return xjs_obj_get_special(vm, obj, &kind, NULL, NULL, NULL, ms) && kind == XJS_OBJ_DATE;
}

static void date_store(XjsVm *vm, XjsVal obj, double ms) {
    XjsVal undef = xjs_undefined();
    xjs_obj_set_special(vm, obj, XJS_OBJ_DATE, undef, undef, undef, ms);
}

static XjsVal date_format(XjsVm *vm, double ms, int mode) {
    if (!isfinite(ms)) {
        if (mode == DATE_ISO) return throw_re(vm, "Invalid time value");
        return mk_str(vm, "Invalid Date");
    }
    double v[9];
    date_fields(vm, ms, mode != DATE_ISO && mode != DATE_RFC, v);
    int y = (int)v[DATE_YEAR], m = (int)v[DATE_MONTH], d = (int)v[DATE_DAY];
    int h = (int)v[DATE_HOUR], min = (int)v[DATE_MINUTE], sec = (int)v[DATE_SECOND];
    int offset = -(int)v[DATE_OFFSET];
    const char *weekday = date_days[(int)v[DATE_WEEKDAY]];
    char buf[96], year[16];
    if (mode == DATE_ISO) {
        if (y < 0 || y > 9999) snprintf(year, sizeof year, "%+07d", y);
        else snprintf(year, sizeof year, "%04d", y);
        snprintf(buf, sizeof buf, "%s-%02d-%02dT%02d:%02d:%02d.%03dZ",
                 year, m+1, d, h, min, sec, (int)v[DATE_MS]);
    } else {
        snprintf(year, sizeof year, "%s%04d", y < 0 ? "-" : "", abs(y));
        if (mode == DATE_RFC) {
            snprintf(buf, sizeof buf, "%s, %02d %s %s %02d:%02d:%02d GMT",
                     weekday, d, date_months[m], year, h, min, sec);
        } else {
            int n = 0;
            if (mode != DATE_CLOCK)
                n = snprintf(buf, sizeof buf, "%s %s %02d %s", weekday, date_months[m], d, year);
            if (mode != DATE_ONLY)
                snprintf(buf+n, sizeof buf - (size_t)n, "%s%02d:%02d:%02d GMT%c%02d%02d",
                         n ? " " : "", h, min, sec, offset < 0 ? '-' : '+', abs(offset)/60, abs(offset)%60);
        }
    }
    return mk_str(vm, buf);
}

/* Scan a length-checked, NUL-terminated JS string. Bound every field so
   malformed input never reaches a signed overflow or a partial sscanf. */
static int date_digits(const char **p, int count) {
    int v = 0;
    for (int i = 0; i < count; ++i) {
        int d = **p - '0';
        if (d < 0 || d > 9) return -1;
        v = v * 10 + d;
        ++*p;
    }
    return v;
}

static bool date_take(const char **p, char c) {
    if (**p != c) return false;
    ++*p;
    return true;
}

static bool date_pair(const char **p, double *v, int max) {
    int d = date_digits(p, 2);
    if (d < 0 || d > max) return false;
    *v = d;
    return true;
}

static bool date_clock(const char **p, double *v, bool iso) {
    if (!date_pair(p, &v[DATE_HOUR], 24) || !date_take(p, ':') ||
        !date_pair(p, &v[DATE_MINUTE], 59)) return false;
    if (date_take(p, ':')) {
        if (!date_pair(p, &v[DATE_SECOND], 59)) return false;
        if (iso && date_take(p, '.')) {
            if (!isdigit((unsigned char)**p)) return false;
            int scale = 100;
            while (isdigit((unsigned char)**p)) {
                v[DATE_MS] += scale * (**p - '0');
                scale /= 10;
                ++*p;
            }
        }
    } else if (!iso) return false;
    return v[DATE_HOUR] != 24 || !(v[DATE_MINUTE] || v[DATE_SECOND] || v[DATE_MS]);
}

static double date_with_offset(XjsVm *vm, const char *p, const double *v, bool local_text) {
    int sign = date_take(&p, '-') ? -1 : date_take(&p, '+') ? 1 : 0;
    if (!sign) return NAN;
    int h = date_digits(&p, 2);
    date_take(&p, ':');
    int m = date_digits(&p, 2);
    if (h < 0 || h > 23 || m < 0 || m > 59 || *p) return NAN;
    int minutes = sign * (h * 60 + m);
    double ms = date_clip(date_make(vm, v, false) - minutes * 60000);
    // Local historical offsets may include seconds. Restore them for our
    // own toString output only. ISO offsets always mean exact minutes.
    if (local_text && isfinite(ms)) {
        int offset = date_offset(vm, ms);
        if (offset / 60 == minutes) ms = date_clip(ms - offset % 60 * 1000);
    }
    return ms;
}

static int date_word(const char **p, const char *const *words, int count) {
    for (int i = 0; i < count; ++i) {
        if (!strncmp(*p, words[i], 3)) {
            *p += 3;
            return i;
        }
    }
    return -1;
}

/* Parse the two human-readable forms emitted by date_format. */
static double date_parse_text(XjsVm *vm, const char *p) {
    double v[7] = {0};
    if (date_word(&p, date_days, 7) < 0) return NAN;
    bool rfc = date_take(&p, ',');
    if (!date_take(&p, ' ')) return NAN;
    if (rfc && (!date_pair(&p, &v[DATE_DAY], 31) || !date_take(&p, ' '))) return NAN;
    v[DATE_MONTH] = date_word(&p, date_months, 12);
    if (v[DATE_MONTH] < 0 || !date_take(&p, ' ')) return NAN;
    if (!rfc && (!date_pair(&p, &v[DATE_DAY], 31) || !date_take(&p, ' '))) return NAN;
    bool minus = date_take(&p, '-');
    int year = date_digits(&p, 4);
    if (year < 0 || !v[DATE_DAY]) return NAN;
    for (int i = 0; i < 2 && isdigit((unsigned char)*p); ++i) year = year * 10 + (*p++ - '0');
    v[DATE_YEAR] = minus ? -year : year;
    if (!date_take(&p, ' ') || !date_clock(&p, v, false) || strncmp(p, " GMT", 4)) return NAN;
    p += 4;
    if (rfc) return *p ? NAN : date_clip(date_make(vm, v, false));
    return date_with_offset(vm, p, v, true);
}

static double date_parse(XjsVm *vm, XjsVal text) {
    size_t len;
    const char *p = xjs_as_cstr(vm, text, &len);
    if (!p || !len || memchr(p, 0, len)) return NAN;
    if (isalpha((unsigned char)*p)) return date_parse_text(vm, p);
    double v[7] = {0, 0, 1};
    bool minus = date_take(&p, '-');
    bool extended = minus || date_take(&p, '+');
    int year = date_digits(&p, extended ? 6 : 4);
    if (year < 0 || (minus && !year)) return NAN;
    v[DATE_YEAR] = minus ? -year : year;
    if (date_take(&p, '-')) {
        int month = date_digits(&p, 2);
        if (month < 1 || month > 12) return NAN;
        v[DATE_MONTH] = month - 1;
        if (date_take(&p, '-') && (!date_pair(&p, &v[DATE_DAY], 31) || !v[DATE_DAY])) return NAN;
    }
    bool timed = date_take(&p, 'T');
    if (timed && !date_clock(&p, v, true)) return NAN;
    if (!*p) return date_clip(date_make(vm, v, timed));
    if (p[0] == 'Z' && !p[1]) return date_clip(date_make(vm, v, false));
    return timed ? date_with_offset(vm, p, v, false) : NAN;
}

static double date_components(XjsVm *vm, int argc, const XjsVal *argv, bool local) {
    if (argc < 1) return NAN;
    double v[7] = {0, 0, 1};
    for (int i = 0; i < argc && i < 7; ++i) {
        v[i] = trunc(xjs_coerce_number(vm, argv[i]));
        if (xjs_has_exception(vm)) return NAN;
    }
    if (v[0] >= 0 && v[0] <= 99) v[0] += 1900;
    return date_clip(date_make(vm, v, local));
}

static XjsVal date_ctor(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)self;
    XjsVal target = xjs_get_new_target(vm);
    if (xjs_is_undefined(target)) return date_format(vm, date_now(vm), DATE_FULL);
    double ms;
    if (!argc) ms = date_now(vm);
    else if (argc > 1) ms = date_components(vm, argc, argv, true);
    else if (!date_value(vm, argv[0], &ms)) {
        XjsVal v = xjs_to_primitive(vm, argv[0], true);
        if (xjs_has_exception(vm)) return xjs_undefined();
        ms = xjs_is_string(v) ? date_parse(vm, v) : date_clip(xjs_coerce_number(vm, v));
    }
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal proto = constructor_prototype(vm, target, xjs_date_prototype(vm));
    if (xjs_has_exception(vm)) return xjs_undefined();
    XjsVal obj = xjs_new_object_proto(vm, proto);
    date_store(vm, obj, ms);
    return obj;
}

static XjsVal date_static(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)self;
    if (!ud) return xjs_f64(date_now(vm));
    if ((uintptr_t)ud == 1) return xjs_f64(date_components(vm, argc, argv, false));
    XjsVal text = xjs_coerce_string(vm, argc ? argv[0] : xjs_undefined());
    return xjs_has_exception(vm) ? xjs_undefined() : xjs_f64(date_parse(vm, text));
}

static XjsVal date_get(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    int op = (int)(uintptr_t)ud;
    double ms, v[9];
    if (!date_value(vm, self, &ms)) return throw_te(vm, "Expected a Date");
    if (op == DATE_TIME || !isfinite(ms)) return xjs_f64(ms);
    if (op == DATE_OFFSET) return xjs_f64(-date_offset(vm, ms) / 60.0);
    date_fields(vm, ms, !(op & DATE_UTC), v);
    if (op == DATE_LEGACY) return xjs_i32((int)v[0] - 1900);
    return xjs_i32((int)v[op & ~DATE_UTC]);
}

static XjsVal date_set(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    int op = (int)(uintptr_t)ud, field = op & ~DATE_UTC;
    bool local = !(op & DATE_UTC);
    double ms, v[9];
    if (!date_value(vm, self, &ms)) return throw_te(vm, "Expected a Date");
    // Conversions can change the receiver. Snapshot [[DateValue]] first.
    // For an invalid date, full-year setters use civil 1970-01-01 00:00.
    if (field != DATE_TIME) {
        if (isfinite(ms)) date_fields(vm, ms, local, v);
        else date_fields(vm, 0, false, v);
    }
    int count = field >= DATE_LEGACY ? 1 : (field <= DATE_DAY ? 3 : 7) - field;
    if (field == DATE_LEGACY) field = DATE_YEAR;
    for (int i = 0; i < count && (i == 0 || i < argc); ++i) {
        double n = i < argc ? xjs_coerce_number(vm, argv[i]) : NAN;
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (field == DATE_TIME) ms = n;
        else v[field+i] = trunc(n);
    }
    if (field != DATE_TIME) {
        if (!isfinite(ms) && field != DATE_YEAR) return xjs_f64(NAN);
        if (op == DATE_LEGACY && v[0] >= 0 && v[0] <= 99) v[0] += 1900;
        ms = date_make(vm, v, local);
    }
    ms = date_clip(ms);
    date_store(vm, self, ms);
    return xjs_f64(ms);
}

static XjsVal date_string(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)argc; (void)argv;
    double ms;
    if (!date_value(vm, self, &ms)) return throw_te(vm, "Expected a Date");
    return date_format(vm, ms, (int)(uintptr_t)ud);
}

static XjsVal date_json(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud; (void)argc; (void)argv;
    if (xjs_is_undefined(self) || xjs_is_null(self)) return throw_te(vm, "Invalid receiver");
    if (!is_object_value(self)) self = box_primitive(vm, self, xjs_undefined());
    xjs_pin(vm, self);
    XjsVal value = xjs_to_primitive(vm, self, false);
    XjsVal out = xjs_undefined();
    if (!xjs_has_exception(vm)) {
        if (xjs_is_number(value) && !isfinite(xjs_as_f64(value))) out = xjs_null();
        else {
            XjsVal fn = xjs_obj_get(vm, self, "toISOString");
            if (!xjs_has_exception(vm)) xjs_call(vm, fn, self, 0, NULL, &out);
        }
    }
    xjs_unpin(vm, self);
    return out;
}

static XjsVal date_primitive(XjsVm *vm, void *ud, XjsVal self, int argc, const XjsVal *argv) {
    (void)ud;
    if (!is_object_value(self)) return throw_te(vm, "Expected an object");
    if (!argc || !xjs_is_string(argv[0])) return throw_te(vm, "Invalid hint");
    size_t len = 0;
    const char *hint = xjs_as_cstr(vm, argv[0], &len);
    bool text = (len == 7 && !memcmp(hint, "default", 7)) || (len == 6 && !memcmp(hint, "string", 6));
    if (!text && !(len == 6 && !memcmp(hint, "number", 6))) return throw_te(vm, "Invalid hint");
    for (int i = 0; i < 2; ++i) {
        XjsVal fn = xjs_obj_get(vm, self, text == (i == 0) ? "toString" : "valueOf");
        if (xjs_has_exception(vm)) return xjs_undefined();
        if (!is_callable(vm, fn)) continue;
        XjsVal out = xjs_undefined();
        xjs_call(vm, fn, self, 0, NULL, &out);
        if (xjs_has_exception(vm) || !is_object_value(out)) return out;
    }
    return throw_te(vm, "Cannot convert Date to a primitive");
}

static void install_date(XjsVm *vm, XjsVal obj_proto) {
    XjsVal ctor = xjs_stdlib_ctor(vm, "Date", 7, date_ctor, NULL);
    XjsVal proto = xjs_class_get_proto(vm, ctor);
    xjs_set_proto(vm, proto, obj_proto);
    xjs_set_builtin_proto(vm, XJS_PROTO_DATE, proto);
    def_fn(vm, ctor, "now", 0, date_static, NULL);
    def_fn(vm, ctor, "UTC", 7, date_static, (void *)1);
    def_fn(vm, ctor, "parse", 1, date_static, (void *)2);
    def_fn(vm, proto, "getTime", 0, date_get, (void *)DATE_TIME);
    def_fn(vm, proto, "valueOf", 0, date_get, (void *)DATE_TIME);
    def_fn(vm, proto, "setTime", 1, date_set, (void *)DATE_TIME);
    def_fn(vm, proto, "getYear", 0, date_get, (void *)DATE_LEGACY);
    def_fn(vm, proto, "setYear", 1, date_set, (void *)DATE_LEGACY);
    def_fn(vm, proto, "getTimezoneOffset", 0, date_get, (void *)DATE_OFFSET);
    static const char *const suffix[] = {
        "FullYear", "Month", "Date", "Hours", "Minutes", "Seconds", "Milliseconds", "Day"
    };
    static const uint8_t arity[] = {3, 2, 1, 4, 3, 2, 1};
    for (uintptr_t which = 0; which <= DATE_UTC; which += DATE_UTC) {
        for (uintptr_t i = 0; i <= DATE_WEEKDAY; ++i) {
            char name[32];
            snprintf(name, sizeof name, "get%s%s", which ? "UTC" : "", suffix[i]);
            def_fn(vm, proto, name, 0, date_get, (void *)(which | i));
            if (i == DATE_WEEKDAY) continue;
            name[0] = 's';
            def_fn(vm, proto, name, arity[i], date_set, (void *)(which | i));
        }
    }
    def_fn(vm, proto, "toString", 0, date_string, (void *)DATE_FULL);
    def_fn(vm, proto, "toDateString", 0, date_string, (void *)DATE_ONLY);
    def_fn(vm, proto, "toTimeString", 0, date_string, (void *)DATE_CLOCK);
    def_fn(vm, proto, "toLocaleString", 0, date_string, (void *)DATE_FULL);
    def_fn(vm, proto, "toLocaleDateString", 0, date_string, (void *)DATE_ONLY);
    def_fn(vm, proto, "toLocaleTimeString", 0, date_string, (void *)DATE_CLOCK);
    def_fn(vm, proto, "toISOString", 0, date_string, (void *)DATE_ISO);
    def_fn(vm, proto, "toUTCString", 0, date_string, (void *)DATE_RFC);
    def_val(vm, proto, "toGMTString", xjs_obj_get(vm, proto, "toUTCString"),
            XJS_PROP_WRITABLE | XJS_PROP_CONFIGURABLE);
    def_fn(vm, proto, "toJSON", 1, date_json, NULL);
    XjsVal prim = xjs_native_info(vm, xjs_new_native_function(vm, date_primitive, NULL), "[Symbol.toPrimitive]", 1);
    xjs_obj_define_prop(vm, proto, xjs_well_known_symbol(4), XJS_PROP_CONFIGURABLE,
                        prim, xjs_undefined(), xjs_undefined());
    xjs_set_builtin_global(vm, "Date", ctor);
}
