#!/usr/bin/env python3
#	$NetBSD$
#
# Copyright (c) 2026 The aiBSD contributors
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions
# are met:
# 1. Redistributions of source code must retain the above copyright
#    notice, this list of conditions and the following disclaimer.
# 2. Redistributions in binary form must reproduce the above copyright
#    notice, this list of conditions and the following disclaimer in the
#    documentation and/or other materials provided with the distribution.
#
# THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
# ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
# IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
# ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
# FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
# DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
# OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
# HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
# LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
# OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
# SUCH DAMAGE.
#
#
# Choose the LC_COLLATE source for every locale share/locale builds,
# from FreeBSD's collation data (external/bsd/freebsd-locale), and
# write Makefile.collate.  Run at import time, with the localedef host
# tool, after a new import or a change to the locale list:
#
#	python3 gen_collate.py /path/to/nblocaledef
#
# A candidate is kept only if it compiles against the locale's own
# charmap.  In order, the candidates are:
#   1. FreeBSD's source for the same name;
#   2. the source FreeBSD itself maps the name to (SAME, LOCALES_MAPPED);
#   3. a source for the same language (and script), in the same codeset,
#      then in any, then FreeBSD's UTF-8 source for it;
#   4. the root order (en_US.UTF-8; pt_PT.ISO8859-15 for single-byte
#      codesets, as FreeBSD uses it).
# UTF-8 locales take the CLDR 49 sources (colldef_unicode), the others
# the per-codeset ones (colldef): the UTF-8 sources define collating
# elements from characters other codesets lack.  A locale with no
# charmap (stateful and some legacy encodings) gets no LC_COLLATE and
# collates as C.

import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
DIST = os.path.join(TOP, "external", "bsd", "freebsd-locale", "dist")
UNI = os.path.join(DIST, "share", "colldef_unicode")
LEG = os.path.join(DIST, "share", "colldef")
MAPS = os.path.join(DIST, "tools", "tools", "locale", "etc", "final-maps")

# Our codeset name -> FreeBSD charmap name, where they differ.
CHARMAP = {"Big5hkscs": None, "eucTW": None, "ct": None,
	   "ISO-2022-JP": None, "ISO-2022-JP-2": None}
# Charmaps the build filters to sequences valid in our encoding.
FILTERED = {"eucKR"}


def our_locales():
	"""The locales Makefile.locale builds."""
	text = open(os.path.join(HERE, "..", "Makefile.locale")).read()
	text = text.replace("\\\n", " ")
	locs = []
	for m in re.finditer(r"^CODESET_(\S+?)=\s*(.*)$", text, re.M):
		for cs in m.group(2).split():
			locs.append("%s.%s" % (m.group(1), cs))
	return sorted(locs)


def freebsd_pairs(makefile, var):
	"""dst -> src pairs from FreeBSD's SAME or LOCALES_MAPPED lines."""
	pairs = {}
	for line in open(makefile):
		m = re.match(r"^%s\+=\s*(\S+)\s+(\S+)" % var, line)
		if m:
			pairs.setdefault(m.group(2), m.group(1))
	return pairs


def sources(d):
	return sorted(f[:-4] for f in os.listdir(d) if f.endswith(".src"))


def lang(loc):
	"""Language and script: sr_Latn_RS and sr_RS.UTF-8@latin are sr-latin."""
	base = loc.split("_")[0]
	if "_Latn_" in loc or loc.endswith("@latin") or \
	    loc.endswith(".ISO8859-2"):
		return base + "-latin" if base == "sr" else base
	return base


def codeset(loc):
	return loc.split(".", 1)[1].split("@")[0]


def candidates(loc, uni, leg, same, mapped):
	cs = codeset(loc)
	if cs == "UTF-8":
		d, srcs = UNI, uni
		order = [loc, same.get(loc)]
		order += [s for s in srcs if lang(s) == lang(loc)]
		order += ["en_US.UTF-8"]
	else:
		d, srcs = LEG, leg
		order = [loc, mapped.get(loc)]
		order += [s for s in srcs if lang(s) == lang(loc) and
		    codeset(s) == cs]
		order += [s for s in srcs if lang(s) == lang(loc)]
	utf8 = loc.split(".")[0] + ".UTF-8"
	tail = []
	if cs != "UTF-8":
		tail = [(UNI, s) for s in [same.get(utf8, utf8)] +
		    [s for s in uni if lang(s) == lang(loc)] if s in uni]
		tail.append((LEG, "pt_PT.ISO8859-15"))
	seen = []
	for s in order:
		if s and s in srcs and (d, s) not in seen:
			seen.append((d, s))
	for t in tail:
		if t not in seen:
			seen.append(t)
	return seen


def charmap_of(loc):
	cs = codeset(loc)
	name = CHARMAP.get(cs, cs)
	if name is None or not os.path.exists(os.path.join(MAPS, "map." + name)):
		return None
	return name


def filter_charmap(name, out):
	"""Keep the entries that are sequences of our EUC (see Makefile)."""
	pat = re.compile(r"^<[^>]*>\s+(\\x[0-7][0-9a-fA-F]|"
	    r"(\\x(a[1-9a-f]|[b-f][0-9a-f])){2})\s*$", re.I)
	inmap = False
	with open(os.path.join(MAPS, "map." + name)) as f, open(out, "w") as o:
		for line in f:
			if line.startswith("CHARMAP"):
				inmap = True
			elif line.startswith("END CHARMAP"):
				inmap = False
			elif inmap and line.startswith("<") and not pat.match(line):
				continue
			o.write(line)


def compiles(localedef, d, src, cmap, tmp):
	mapfile = os.path.join(MAPS, "map." + cmap)
	if cmap in FILTERED:
		mapfile = os.path.join(tmp, "map." + cmap)
		if not os.path.exists(mapfile):
			filter_charmap(cmap, mapfile)
	out = os.path.join(tmp, "out")
	r = subprocess.run([localedef, "-D", "-U", "-i",
	    os.path.join(d, src + ".src"), "-f", mapfile, out],
	    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
	return r.returncode == 0


def main():
	if len(sys.argv) != 2:
		sys.exit("usage: gen_collate.py localedef")
	localedef = sys.argv[1]
	uni, leg = sources(UNI), sources(LEG)
	same = freebsd_pairs(os.path.join(UNI, "Makefile"), "SAME")
	same.update(freebsd_pairs(os.path.join(UNI, "Makefile"),
	    "LOCALES_MAPPED"))
	mapped = freebsd_pairs(os.path.join(LEG, "Makefile"), "LOCALES_MAPPED")
	rows, none = [], []
	with tempfile.TemporaryDirectory() as tmp:
		for loc in our_locales():
			cmap = charmap_of(loc)
			chosen = None
			if cmap is not None:
				for d, src in candidates(loc, uni, leg, same, mapped):
					if compiles(localedef, d, src, cmap, tmp):
						chosen = (d, src)
						break
			if chosen is None:
				none.append(loc)
				continue
			rows.append((loc, os.path.basename(chosen[0]), chosen[1], cmap))
	with open(os.path.join(HERE, "Makefile.collate"), "w") as o:
		o.write("#\t$NetBSD$\n#\n")
		o.write("# Generated by gen_collate.py; do not edit.\n")
		o.write("# locale: source directory, source, charmap.\n")
		o.write("# Collating as C, no charmap or no source: %s\n\n" %
		    " ".join(none))
		for loc, d, src, cmap in rows:
			o.write("COLLATE_LOCALES+=\t%s\n" % loc)
			o.write("COLLSRC_%s=\t%s/%s\n" % (loc, d, src))
			o.write("COLLMAP_%s=\t%s\n" % (loc, cmap))
	print("%d locales, %d as C: %s" % (len(rows), len(none), " ".join(none)))


if __name__ == "__main__":
	main()
