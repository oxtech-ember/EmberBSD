/*	$NetBSD: msg.md.en,v 1.5 2024/01/16 21:04:26 gson Exp $	*/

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

/* MD Message catalog -- Russian, i386 version */

message md_hello
{
}

message md_may_remove_boot_medium
{
}

message Keyboard_type {Тип клавиатуры}
message kb_default {us}

message dobad144
{Установка таблицы дефектных блоков...
}

message getboottype
{Выберите обычные или последовательные загрузочные блоки.

Обычные блоки используют консоль BIOS, как правило монитор и клавиатуру.
Последовательные блоки используют выбранный последовательный порт.

Выбранные загрузочные блоки: }

message console_PC {Консоль BIOS}
message console_com {Последовательный порт com%d, %d бод}
message console_unchanged {Сохранить}

message Bootblocks_selection
{Выбор загрузочных блоков}
message Use_normal_bootblocks	{Использовать консоль BIOS}
message Use_serial_com0		{Использовать последовательный порт com0}
message Use_serial_com1		{Использовать последовательный порт com1}
message Use_serial_com2		{Использовать последовательный порт com2}
message Use_serial_com3		{Использовать последовательный порт com3}
message serial_baud_rate	{Задать скорость последовательного порта}
message Use_existing_bootblocks	{Сохранить текущие загрузочные блоки}

message dobootblks
{Установка загрузочных блоков на %s...
}

message onebiosmatch
{Выбранный диск соответствует следующему диску BIOS:

}

message onebiosmatch_header
{ Номер BIOS   Цил.  Гол. Секторы Всего секторов   ГБ
------ --------- ----- ------- ------------- ----
}

message onebiosmatch_row
{%#6x %9d %5d %7d %13u %3u
}

message This_is_the_correct_geometry
{Геометрия верна}
message Set_the_geometry_by_hand
{Задать геометрию вручную}
message Use_one_of_these_disks
{Выбрать один из этих дисков}

message biosmultmatch
{Выбранный диск соответствует следующим дискам BIOS:

}

message biosmultmatch_header
{     Номер BIOS   Цил.  Гол. Секторы Всего секторов   ГБ
   ------ --------- ----- ------- ------------- ----
}

message biosmultmatch_row
{%-1d: %#6x %9d %5d %7d %13u %3u
}

message biosgeom_advise
{
Установщик однозначно сопоставил выбранный диск с диском BIOS.
Геометрия, скорее всего, верна. Значения 1023, 255 и 63 для цилиндров,
головок и секторов допустимы.
Меняйте геометрию, только если вы уверены, что BIOS сообщает неверные значения.
}

message pickdisk
{Выберите диск: }

message partabovechs
{Раздел EmberBSD выходит за пределы области диска, доступной BIOS.
Загрузка с раздела может оказаться невозможной.
Продолжить?

(Ответ "нет" вернёт вас к редактированию разделов.)}

message missing_bootmenu_text
{На диске есть несколько операционных систем. Пункт меню загрузки
не задан ни для активного раздела, ни для раздела EmberBSD.

Вернуться к редактированию разделов, чтобы добавить пункт меню загрузки?}

message no_extended_bootmenu
{Вы добавили расширенный раздел в меню загрузки. Похоже, BIOS
не поддерживает команду чтения, которую использует этот загрузчик.
Продолжить?

(Ответ "нет" вернёт вас к редактированию разделов.)}

message installbootsel
{Для выбора операционной системы нужен загрузчик EmberBSD с меню.

Сейчас он не установлен. Установить его?}

message installmbr
{Похоже, загрузочный код в главной загрузочной записи повреждён.

Установить загрузочный код EmberBSD?}

message updatembr
{Обновить загрузочный код в главной загрузочной записи до последней версии EmberBSD?}

message set_kernel_1	{Ядро (GENERIC)}
message set_kernel_2	{Ядро (GENERIC_KASLR)}
