/*	$NetBSD: msg.pm.en,v 1.4 2020/11/05 11:10:11 martin Exp $	*/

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

/* extended partition manager message catalog -- Russian, machine independent */

message fillzeros {Заполнить нулями}
message fillrandom {Заполнить случайными данными}
message raid0 {0 - Чередование блоков без избыточности.}
message raid1 {1 - Зеркалирование. Второй диск хранит полную копию данных.}
message raid4 {4 - Чередование блоков с чётностью на отдельном диске.}
message raid5 {5 - Чередование блоков с распределённой чётностью.}

message wannaunblock {
Устройство заблокировано. Его изменение может вызвать ошибки. Принудительно разблокировать устройство и продолжить?}
message wannatry {Попробовать?}
message create_cgd {Создать зашифрованный том (CGD)}
message create_vnd {Создать образ виртуального диска (VND)}
message create_vg {Создать группу томов (LVM VG)}
message create_lv {Создать логический том}
message create_raid {Создать программный RAID}
message updpmlist {Обновить список устройств}
message savepm {Сохранить изменения}
message pmblocked {ЗАБЛОКИРОВАНО}
message pmunchanged {БЕЗ ИЗМЕНЕНИЙ}
message pmused {ЗАНЯТО}
message pmmounted {(смонтировано)}
message pmunused {(не используется)}
message pmgptdisk {Диск с таблицей GPT}

message finishpm {Завершить разметку}
message limitcount {Достигнут предел числа устройств}
message invaliddev {Недопустимое устройство}
message avdisks {Доступные диски:}
message nofreedev {Не удалось выделить узел устройства}
message partman_header
{Расширенный редактор разделов. Ниже перечислены диски и разделы.
Для RAID, LVM или CGD создайте разделы нужного типа, затем RAID,
группу LVM или CGD и сохраните изменения. После сохранения создайте
разделы внутри RAID или CGD либо логические тома в группе LVM.}

/* used to form strings like: "vnd0 on /var/tmp/disk1.img" */
message	pm_menu_on {на}
/* Called with:                         Example
 *  $0 = device name                    raid0
 *  $1 = raid level			1
 */
message raid_menufmt {$0 (уровень $1)}
message raid_err_menufmt {RAID БЕЗ ДИСКОВ}
message raid_disks_fmt {Диски}
message raid_spares_fmt {Резервные диски}
message raid_level_fmt {Уровень RAID}
message raid_numrow_fmt {Число рядов}
message raid_numcol_fmt {Число столбцов}
message raid_numspare_fmt {Число резервных дисков}
message raid_sectpersu_fmt {Секторов в блоке чередования}
message raid_superpar_fmt {Блоков чередования в группе чётности}
message raid_superrec_fmt {Блоков чередования в единице восстановления}
message raid_nomultidim {Многомерные массивы не поддерживаются}
message raid_numrow_ask {Число рядов?}
message raid_numcol_ask {Число столбцов?}
message raid_numspare_ask {Число резервных дисков?}
message raid_sectpersu_ask {Секторов в блоке чередования?}
message raid_superpar_ask {Блоков чередования в группе чётности?}
message raid_superrec_ask {Блоков чередования в единице восстановления?}
message raid_disks {Диски в RAID:}
message vnd_err_menufmt {ПУТЬ НЕ ЗАДАН}
message vnd_assign {НАЗНАЧИТЬ}
message vnd_path_fmt {Путь к файлу}
message vnd_assign_fmt {Создать образ}
message vnd_size_fmt {Размер}
message vnd_ro_fmt {Только чтение}
message vnd_geom_fmt {Задать геометрию вручную}
message vnd_bps_fmt {Байт в секторе}
message vnd_spt_fmt {Секторов на дорожку}
message vnd_tpc_fmt {Дорожек на цилиндр}
message vnd_cyl_fmt {Цилиндры}
message vnd_path_ask {Путь к файлу?}
message vnd_size_ask {Размер (МБ)?}
message vnd_bps_ask {Байт в секторе?}
message vnd_spt_ask {Секторов на дорожку?}
message vnd_tpc_ask {Дорожек на цилиндр?}
message vnd_cyl_ask {Число цилиндров?}
message cgd_err_menufmt {ДИСК НЕ ВЫБРАН}
message cgd_dev_fmt {Устройство}
message cgd_enc_fmt {Шифрование}
message cgd_key_fmt {Размер ключа}
message cgd_iv_fmt {Алгоритм начального вектора (IV)}
message cgd_keygen_fmt {Способ получения ключа}
message cgd_verif_fmt {Способ проверки}
message lvm_disks {Диски в группе томов}
message lvm_err_menufmt {ПУСТАЯ ГРУППА ТОМОВ}
message lvm_disks_fmt {Физические тома}
message lvm_name_fmt {Имя}
message lvm_maxlv_fmt {Предел числа логических томов}
message lvm_maxpv_fmt {Предел числа физических томов}
message lvm_extsiz_fmt {Размер физической единицы размещения}
message lvm_name_ask {Имя?}
message lvm_maxlv_ask {Предел числа логических томов?}
message lvm_maxpv_ask {Предел числа физических томов?}
message lvm_extsiz_ask {Размер физической единицы размещения?}
message lvmlv_menufmt {Логический том}
message lvmlv_name_fmt {Имя}
message lvmlv_size_fmt {Размер}
message lvmlv_ro_fmt {Только чтение}
message lvmlv_cont_fmt {Непрерывное размещение}
message lvmlv_extnum_fmt {Число логических единиц размещения}
message lvmlv_minor_fmt {Младший номер устройства}
message lvmlv_mirrors_fmt {Число зеркал}
message lvmlv_regsiz_fmt {Размер области журнала зеркала}
message lvmlv_pers_fmt {Постоянный младший номер устройства}
message lvmlv_readahsect_fmt {Секторов упреждающего чтения}
message lvmlv_stripes_fmt {Число полос чередования}
message lvmlv_stripesiz_fmt {Размер полосы чередования}
message lvmlv_zero_fmt {Обнулить первый КБ}
message lvmlv_name_ask {Имя?}
message lvmlv_size_ask {Размер (МБ)?}
message lvmlv_extnum_ask {Число логических единиц размещения?}
message lvmlv_minor_ask {Младший номер устройства?}
message lvmlv_mirrors_ask {Число зеркал?}
message lvmlv_regsiz_ask {Размер области журнала зеркала?}
message lvmlv_readahsect_ask {Секторов упреждающего чтения?}
message lvmlv_stripes_ask {Число полос чередования?}

message notsupported {Операция не поддерживается}
message edit_parts {Редактировать разделы}
message switch_parts {Сменить схему разметки}
message fmtasraid {Подготовить для RAID}
message fmtaslvm {Подготовить как физический том LVM}
message encrypt {Зашифровать (CGD)}
message erase {Безопасно стереть}
message undo {Отменить изменения}
message unconfig {Снять настройку}
message edit {Изменить}
message doumount {Принудительно размонтировать}
