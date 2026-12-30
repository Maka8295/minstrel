#define _GNU_SOURCE
#include "minstrel.h"

#include <ctype.h>
#include <iconv.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);

	if (!p) {
		fputs("minstrel: out of memory\n", stderr);
		abort();
	}
	return p;
}

void *xcalloc(size_t n, size_t sz)
{
	void *p = calloc(n ? n : 1, sz ? sz : 1);

	if (!p) {
		fputs("minstrel: out of memory\n", stderr);
		abort();
	}
	return p;
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p) {
		fputs("minstrel: out of memory\n", stderr);
		abort();
	}
	return p;
}

char *xstrdup(const char *s)
{
	size_t n = strlen(s) + 1;

	return memcpy(xmalloc(n), s, n);
}

char *xstrndup(const char *s, size_t n)
{
	char *p = xmalloc(n + 1);

	memcpy(p, s, n);
	p[n] = 0;
	return p;
}

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	char *p;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	p = xmalloc(n + 1);
	va_start(ap, fmt);
	vsnprintf(p, n + 1, fmt, ap);
	va_end(ap);
	return p;
}

void str_addn(Str *b, const char *s, size_t n)
{
	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		b->s = xrealloc(b->s, b->cap);
	}
	memcpy(b->s + b->len, s, n);
	b->len += n;
	b->s[b->len] = 0;
}

void str_add(Str *b, const char *s)
{
	str_addn(b, s, strlen(s));
}

void str_addf(Str *b, const char *fmt, ...)
{
	va_list ap;
	char tmp[1024];
	int n;

	va_start(ap, fmt);
	n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n < (int)sizeof(tmp)) {
		str_addn(b, tmp, n);
	} else {
		char *big = xmalloc(n + 1);

		va_start(ap, fmt);
		vsnprintf(big, n + 1, fmt, ap);
		va_end(ap);
		str_addn(b, big, n);
		free(big);
	}
}

int utf8_next(const char **p)
{
	const unsigned char *s = (const unsigned char *)*p;
	int cp, n, i;

	if (s[0] < 0x80) {
		*p += 1;
		return s[0];
	}
	if ((s[0] & 0xE0) == 0xC0) {
		cp = s[0] & 0x1F;
		n = 1;
	} else if ((s[0] & 0xF0) == 0xE0) {
		cp = s[0] & 0x0F;
		n = 2;
	} else if ((s[0] & 0xF8) == 0xF0) {
		cp = s[0] & 0x07;
		n = 3;
	} else {
		*p += 1;
		return 0xFFFD;
	}
	for (i = 1; i <= n; i++) {
		if ((s[i] & 0xC0) != 0x80) {
			*p += i;
			return 0xFFFD;
		}
		cp = (cp << 6) | (s[i] & 0x3F);
	}
	*p += n + 1;
	return cp;
}

int utf8_put(char *out, int cp)
{
	unsigned char *o = (unsigned char *)out;

	if (cp < 0x80) {
		o[0] = cp;
		return 1;
	}
	if (cp < 0x800) {
		o[0] = 0xC0 | (cp >> 6);
		o[1] = 0x80 | (cp & 0x3F);
		return 2;
	}
	if (cp < 0x10000) {
		o[0] = 0xE0 | (cp >> 12);
		o[1] = 0x80 | ((cp >> 6) & 0x3F);
		o[2] = 0x80 | (cp & 0x3F);
		return 3;
	}
	o[0] = 0xF0 | (cp >> 18);
	o[1] = 0x80 | ((cp >> 12) & 0x3F);
	o[2] = 0x80 | ((cp >> 6) & 0x3F);
	o[3] = 0x80 | (cp & 0x3F);
	return 4;
}

bool utf8_valid(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;

	while (*p) {
		int n;

		if (*p < 0x80)
			n = 0;
		else if ((*p & 0xE0) == 0xC0 && *p >= 0xC2)
			n = 1;
		else if ((*p & 0xF0) == 0xE0)
			n = 2;
		else if ((*p & 0xF8) == 0xF0 && *p <= 0xF4)
			n = 3;
		else
			return false;
		p++;
		while (n--) {
			if ((*p & 0xC0) != 0x80)
				return false;
			p++;
		}
	}
	return true;
}

/* base letters for U+00C0..U+017F; '?' keeps the character as it is */
static const char latin_fold[] =
	"aaaaaa?ceeeeiiii" "dnooooo?ouuuuy?s" "aaaaaa?ceeeeiiii" "dnooooo?ouuuuy?y"
	"aaaaaaccccccccdd" "ddeeeeeeeeeegggg" "gggghhhhiiiiiiii" "ii??jjkk?lllllll"
	"lllnnnnnn???oooo" "oo??rrrrrrssssss" "ssttttttuuuuuuuu" "uuuuwwyyyzzzzzz?";

char *fold_text(const char *s)
{
	Str b = { 0 };
	char tmp[4];

	if (!s)
		s = "";
	while (*s) {
		int cp = utf8_next(&s);

		if (cp < 0x80) {
			cp = tolower(cp);
		} else if (cp >= 0xC0 && cp <= 0x17F) {
			char c = latin_fold[cp - 0xC0];

			if (c != '?')
				cp = c;
		} else if (cp >= 0xFF01 && cp <= 0xFF5E) {
			cp = tolower(cp - 0xFF01 + 0x21);
		} else if (cp == 0x3000) {
			cp = ' ';
		} else if (cp == 0x2019 || cp == 0x2018) {
			cp = '\'';
		} else if (cp >= 0x0300 && cp <= 0x036F) {
			continue;	/* combining marks */
		} else if (cp >= 0x0410 && cp <= 0x042F) {
			cp += 0x20;	/* Cyrillic */
		} else if (cp >= 0x0391 && cp <= 0x03A9) {
			cp += 0x20;	/* Greek */
		}
		str_addn(&b, tmp, utf8_put(tmp, cp));
	}
	if (!b.s)
		return xstrdup("");
	return b.s;
}

char *sort_key(const char *s)
{
	char *f = fold_text(s);
	char *p = f;

	while (*p == ' ' || *p == '"' || *p == '\'' || *p == '(' || *p == '[')
		p++;
	if (!strncmp(p, "the ", 4))
		p += 4;
	if (p != f)
		memmove(f, p, strlen(p) + 1);
	return f;
}

static char *convert(const char *from, const char *s)
{
	iconv_t cd = iconv_open("UTF-8", from);
	size_t inleft = strlen(s), outleft = inleft * 4 + 1;
	char *out = xmalloc(outleft), *o = out;
	char *in = (char *)s;

	if (cd == (iconv_t)-1) {
		free(out);
		return NULL;
	}
	if (iconv(cd, &in, &inleft, &o, &outleft) == (size_t)-1) {
		iconv_close(cd);
		free(out);
		return NULL;
	}
	iconv_close(cd);
	*o = 0;
	return out;
}

/* Does text that is not UTF-8 read as Shift-JIS?  Both that and Windows-1252
 * accept nearly any bytes, so go by what the text looks like: Japanese comes
 * in runs of characters, while accents and curly quotes stand alone between
 * letters. */
static bool reads_as_sjis(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;
	int japanese = 0, western = 0, run = 0, lead = 0;

	for (;;) {
		int len = 0;

		if ((p[0] >= 0x81 && p[0] <= 0x9F) || (p[0] >= 0xE0 && p[0] <= 0xFC)) {
			if (p[1] < 0x40 || p[1] == 0x7F || p[1] > 0xFC)
				return false;
			len = 2;
		} else if (p[0] >= 0xA1 && p[0] <= 0xDF) {
			len = 1;	/* half-width kana */
		}
		if (len) {
			if (!run++)
				lead = p[0];
			p += len;
			continue;
		}
		if (run >= 2)
			japanese += run;
		else if (run && lead < 0xA0 && strchr("\x81\x82\x83\x86\x87\x88\x89\x8D\x8F\x90\x9D", lead))
			japanese++;	/* no letter or quote in Windows-1252 */
		else if (run)
			western++;
		run = 0;
		if (!*p)
			return japanese > western;
		p++;
	}
}

char *to_utf8(const char *s)
{
	char *r;

	if (utf8_valid(s))
		return xstrdup(s);
	if (reads_as_sjis(s) && (r = convert("CP932", s)))
		return r;
	if ((r = convert("WINDOWS-1252", s)))
		return r;
	if ((r = convert("CP932", s)))
		return r;
	if ((r = convert("ISO-8859-1", s)))
		return r;
	return xstrdup("?");
}

const char *path_base(const char *path)
{
	const char *s = strrchr(path, '/');

	return s ? s + 1 : path;
}

const char *path_ext(const char *path)
{
	const char *b = path_base(path);
	const char *d = strrchr(b, '.');

	return d && d != b ? d + 1 : "";
}

char *path_dir(const char *path)
{
	const char *s = strrchr(path, '/');

	if (!s)
		return xstrdup(".");
	if (s == path)
		return xstrdup("/");
	return xstrndup(path, s - path);
}

bool file_exists(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

bool dir_exists(const char *path)
{
	struct stat st;

	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int mkdir_p(const char *path)
{
	char *tmp = xstrdup(path);
	char *p;

	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
	free(tmp);
	return dir_exists(path) ? 0 : -1;
}

char *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	Str b = { 0 };
	char buf[65536];
	size_t n;

	if (!f)
		return NULL;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		str_addn(&b, buf, n);
	fclose(f);
	if (!b.s)
		b.s = xstrdup("");
	if (len)
		*len = b.len;
	return b.s;
}

int write_file_atomic(const char *path, const char *data, size_t len)
{
	char *tmp = xasprintf("%s.tmp%d", path, (int)getpid());
	FILE *f = fopen(tmp, "wb");
	int ok;

	if (!f) {
		free(tmp);
		return -1;
	}
	ok = fwrite(data, 1, len, f) == len;
	ok = fflush(f) == 0 && ok;
	ok = fclose(f) == 0 && ok;
	if (ok)
		ok = rename(tmp, path) == 0;
	if (!ok)
		unlink(tmp);
	free(tmp);
	return ok ? 0 : -1;
}

int64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int64_t wall_time(void)
{
	return (int64_t)time(NULL);
}

void fmt_time(char *buf, size_t n, int ms)
{
	int s = ms / 1000;

	if (s < 0)
		s = 0;
	if (s >= 3600)
		snprintf(buf, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(buf, n, "%d:%02d", s / 60, s % 60);
}

void fmt_count(char *buf, size_t n, long v)
{
	char tmp[32];
	int len = snprintf(tmp, sizeof(tmp), "%ld", v);
	int i, o = 0;

	for (i = 0; i < len && o + 2 < (int)n; i++) {
		buf[o++] = tmp[i];
		if (tmp[i] != '-' && (len - i - 1) % 3 == 0 && i != len - 1)
			buf[o++] = ',';
	}
	buf[o] = 0;
}

void fmt_span(char *buf, size_t n, double s)
{
	if (s < 3600)
		snprintf(buf, n, "%d min", (int)(s / 60 + 0.5));
	else if (s < 86400 * 2)
		snprintf(buf, n, "%.1f hours", s / 3600);
	else
		snprintf(buf, n, "%.1f days", s / 86400);
}

void fmt_size(char *buf, size_t n, double b)
{
	if (b < 1e9)
		snprintf(buf, n, "%.0f MB", b / 1e6);
	else
		snprintf(buf, n, "%.1f GB", b / 1e9);
}

/* ---------- map ---------- */

static uint64_t hash_str(const char *s)
{
	uint64_t h = 1469598103934665603ULL;

	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 1099511628211ULL;
	}
	return h;
}

static void map_grow(Map *m)
{
	size_t ocap = m->cap, i;
	char **ok = m->keys;
	void **ov = m->vals;

	m->cap = ocap ? ocap * 2 : 1024;
	m->keys = xcalloc(m->cap, sizeof(char *));
	m->vals = xcalloc(m->cap, sizeof(void *));
	m->n = 0;
	for (i = 0; i < ocap; i++) {
		if (ok[i]) {
			size_t j = hash_str(ok[i]) & (m->cap - 1);

			while (m->keys[j])
				j = (j + 1) & (m->cap - 1);
			m->keys[j] = ok[i];
			m->vals[j] = ov[i];
			m->n++;
		}
	}
	free(ok);
	free(ov);
}

void *map_get(const Map *m, const char *key)
{
	size_t j;

	if (!m->cap)
		return NULL;
	j = hash_str(key) & (m->cap - 1);
	while (m->keys[j]) {
		if (!strcmp(m->keys[j], key))
			return m->vals[j];
		j = (j + 1) & (m->cap - 1);
	}
	return NULL;
}

void map_put(Map *m, const char *key, void *val)
{
	size_t j;

	if ((m->n + 1) * 2 > m->cap)
		map_grow(m);
	j = hash_str(key) & (m->cap - 1);
	while (m->keys[j]) {
		if (!strcmp(m->keys[j], key)) {
			m->vals[j] = val;
			return;
		}
		j = (j + 1) & (m->cap - 1);
	}
	m->keys[j] = xstrdup(key);
	m->vals[j] = val;
	m->n++;
}

void map_free(Map *m)
{
	size_t i;

	for (i = 0; i < m->cap; i++)
		free(m->keys[i]);
	free(m->keys);
	free(m->vals);
	memset(m, 0, sizeof(*m));
}

/* ---------- directories ---------- */

static const char *xdg_dir(const char *override, const char *xdg, const char *fallback, char *buf, size_t n)
{
	const char *e;

	if (buf[0])
		return buf;
	if ((e = getenv(override)) && *e) {
		snprintf(buf, n, "%s", e);
	} else if ((e = getenv(xdg)) && *e) {
		snprintf(buf, n, "%s/minstrel", e);
	} else {
		e = getenv("HOME");
		snprintf(buf, n, "%s/%s/minstrel", e ? e : ".", fallback);
	}
	mkdir_p(buf);
	return buf;
}

const char *config_dir(void)
{
	static char buf[1024];

	return xdg_dir("MINSTREL_CONFIG_DIR", "XDG_CONFIG_HOME", ".config", buf, sizeof(buf));
}

const char *data_dir(void)
{
	static char buf[1024];

	return xdg_dir("MINSTREL_DATA_DIR", "XDG_DATA_HOME", ".local/share", buf, sizeof(buf));
}
