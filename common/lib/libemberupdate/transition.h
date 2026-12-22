/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef EMBER_UPDATE_TRANSITION_H
#define EMBER_UPDATE_TRANSITION_H

#include "profile.h"

/* Keep every device property except the OS selector and its kernel inputs. */
static inline int
eu_same_value(const struct eu_json *a, const struct eu_json *b)
{
	if (!a || !b || a->type != b->type)
		return 0;
	if (a->type == EU_STRING)
		return !strcmp(a->text, b->text);
	if (a->type == EU_REAL)
		return 0;
	if (a->type != EU_OBJECT && a->type != EU_ARRAY)
		return a->integer == b->integer;
	const struct eu_json *p = a->child, *q = b->child;
	for (; p && q; p = p->next, q = q->next)
		if (!eu_same_value(p, a->type == EU_OBJECT ? eu_get(b, p->key) : q))
			return 0;
	return !p && !q;
}

static inline int
eu_profile_transition(const struct eu_json *old, const struct eu_json *next)
{
	const char *a = eu_string(eu_get(old, "profile"));
	const char *b = eu_string(eu_get(next, "profile"));
	const char *tag = eu_string(eu_get(next, "kernel"));
	const char *dir = eu_string(eu_get(next, "module_directory"));
	const struct eu_json *mods = eu_get(next, "modules");
	const char *chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
	if (eu_profile_adapter(old) != EU_ADAPTER_EFI || !eu_get(old, "shared_data") ||
	    !a || !b || !*b || !strcmp(a, b) || !tag || tag[0] != '(' ||
	    !strspn(tag + 1, chars) || strcmp(tag + 1 + strspn(tag + 1, chars), ")") ||
	    !mods || mods->type != EU_ARRAY || !mods->child || !dir ||
	    strncmp(dir, "stand/", 6))
		return 0;
	const char *arch = dir + 6;
	size_t len = strspn(arch, chars);
	if (!len || arch[len] != '/')
		return 0;
	const char *version = arch + len + 1;
	size_t major_len = strspn(version, "0123456789");
	if (!major_len || version[major_len] != '.')
		return 0;
	const char *minor_part = version + major_len + 1;
	size_t minor_len = strspn(minor_part, "0123456789");
	if (!minor_len || strcmp(minor_part + minor_len, "/modules"))
		return 0;
	const char *prior = eu_string(eu_get(old, "module_directory"));
	if (!prior || strncmp(prior, dir, (size_t)(version - dir)))
		return 0;
	for (const struct eu_json *m = mods->child; m; m = m->next) {
		const char *name = eu_string(m);
		if (!name || !*name || name[strspn(name, chars)] != 0)
			return 0;
		for (const struct eu_json *n = mods->child; n != m; n = n->next)
			if (!strcmp(name, eu_string(n)))
				return 0;
	}
	const struct eu_json *p = old->child, *q = next->child;
	for (; p && q; p = p->next, q = q->next) {
		const struct eu_json *v = eu_get(next, p->key);
		if (!v)
			return 0;
		if (strcmp(p->key, "profile") && strcmp(p->key, "kernel") &&
		    strcmp(p->key, "module_directory") && strcmp(p->key, "modules") &&
		    !eu_same_value(p, v))
			return 0;
	}
	return !p && !q;
}
#endif
