#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Run the BMI270 setup, reading and bus functions against a host model."""

import argparse
import pathlib
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("--cc", required=True)
parser.add_argument("--out-dir", required=True)
args = parser.parse_args()

here = pathlib.Path(__file__).resolve()
source = (here.parent.parent / "bmi270_driver.c").read_text(encoding="utf-8")
out_dir = pathlib.Path(args.out_dir).resolve()
out_dir.mkdir(parents=True, exist_ok=True)


def function(result, name):
    start = source.index("static " + result + "\n" + name + "(")
    return source[start:source.index("\n}\n", start) + 3]


types = source[source.index("#define BMI270_NSENSORS"):
               source.index("static const char * const bmi270_sensor_desc")]
parts = [types, "static void bmi270_delay_us(uint32_t, void *);\n"] + [
    function(*item) for item in (
        ("int8_t", "bmi270_switch"), ("int8_t", "bmi270_configure"),
        ("bool", "bmi270_suspend"), ("void", "bmi270_read"),
        ("void", "bmi270_refresh"),
        ("int", "bmi270_exec"), ("int8_t", "bmi270_i2c_read"),
        ("int8_t", "bmi270_i2c_write"), ("void", "bmi270_delay_us"))]
fixture = here.with_suffix(".c").read_text(encoding="utf-8")
cfile = out_dir / "t_bmi270_driver.c"
cfile.write_text(fixture.replace("/* INCLUDE_PRODUCTION */", "\n".join(parts)),
                 encoding="utf-8")
binary = out_dir / "t_bmi270_driver"
subprocess.run(
    [
        args.cc,
        "-std=c11",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize-recover=all",
        str(cfile),
        "-o",
        str(binary),
    ],
    check=True,
)
subprocess.run([str(binary)], check=True)
print("BMI270 setup, reading and bus handling passed")
