/*	$NetBSD: msg.mbr.en,v 1.4 2019/06/12 06:20:17 martin Exp $	*/

/*
 * Copyright 1997 Piermont Information Systems Inc.
 * All rights reserved.
 *
 * Written by Philip A. Nelson for Piermont Information Systems Inc.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 * 3. The name of Piermont Information Systems Inc. may not be used to endorse
 *    or promote products derived from this software without specific prior
 *    written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY PIERMONT INFORMATION SYSTEMS INC. ``AS IS''
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL PIERMONT INFORMATION SYSTEMS INC. BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF
 * THE POSSIBILITY OF SUCH DAMAGE.
 *
 */

/* MBR Message catalog -- Russian, i386 version */

/* NB: Lines ending in spaces force line breaks */

message mbr_part_header_1	{Тип}
message mbr_part_header_2	{Монтирование}
.if BOOTSEL
message mbr_part_header_3	{Меню загрузки}
.endif

message noactivepart
{Активный раздел не выбран. Система может не загрузиться.}

message fixactivepart
{
Пометить раздел EmberBSD на диске как активный?}

message setbiosgeom
{
Укажите геометрию диска для BIOS.
Введите число секторов на дорожку (до 63) и число головок (до 256).
Число цилиндров будет вычислено по размеру диска.


}

message nobiosgeom
{Установщик не смог определить геометрию диска для BIOS.
Физическая геометрия: цилиндров %d, секторов %d, головок %d
}

message biosguess
{Предполагаемая геометрия BIOS по данным диска:
цилиндров %d, секторов %d, головок %d
}

message realgeom
{Физическая геометрия: %d цил., %d гол., %d сект. (для справки)
}

message biosgeom
{Геометрия BIOS: %d цил., %d гол., %d сект.
}

message ptn_active
{активный}
.if BOOTSEL
message bootmenu
{меню загрузки}
message boot_dflt
{по умолчанию}
.endif

message mbr_get_ptn_id {Тип раздела (0..255)}
message Only_one_extended_ptn {Допускается только один расширенный раздел}

message mbr_flags	{ad}
message mbr_flag_desc
.if BOOTSEL
{, (a) активный, (d) загрузка по умолчанию}
.else
{, (a) активный}
.endif

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = outer partitioning name	Master Boot Record (MBR)
 *  $2 = short version of $1		MBR
 */
message dofdisk
{Запись таблицы разделов $2 на $0...
}

message wmbrfail
{Не удалось перезаписать MBR. Продолжение невозможно.}

message mbr_inside_ext
{Начало раздела должно находиться внутри расширенного раздела}

message mbr_ext_nofit
{Расширенный раздел должен вмещать все вложенные разделы}

message mbr_ext_not_empty
{Нельзя удалить непустой расширенный раздел}

message mbr_no_free_primary_have_ext
{Раздел находится вне расширенного раздела. В главной загрузочной записи нет свободной позиции.}

message mbr_no_free_primary_no_ext
{В главной загрузочной записи нет свободной позиции.
Можно удалить один раздел, создать расширенный раздел и добавить удалённый раздел в него.}

.if 0
.if BOOTSEL
message Set_timeout_value
{Задать время ожидания}

message bootseltimeout
{Время ожидания в меню загрузки: %d
}

.endif
.endif

message parttype_mbr {Главная загрузочная запись (MBR)}
message parttype_mbr_short {MBR}

message mbr_type_invalid	{Неверный тип раздела (0..255)}
