/*      $NetBSD: msg.entropy.en,v 1.4 2022/04/21 17:30:15 martin Exp $  */

/*
 * Copyright (c) 2020 The NetBSD Foundation, Inc.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE NETBSD FOUNDATION, INC. AND CONTRIBUTORS
 * ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 * TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE FOUNDATION OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 */

message Configure_entropy	{Настроить источник случайных данных}

message continue_without_entropy	{Продолжить без настройки}

message not_enough_entropy
{Системе не хватает случайных данных для криптографических операций.
Эти данные нужны для безопасного создания ключей, например ключей узла SSH.

Если установка предназначена для рабочей эксплуатации, настройте источник случайных данных сейчас.

Можно загрузить случайные данные с другого компьютера или ввести их вручную.

Если у вас есть генератор случайных данных с USB, подключите его и выберите пункт "Проверить снова".}

message entropy_add_manually		{Ввести случайные символы вручную}
message entropy_download_raw		{Загрузить случайные данные в двоичном виде}
message	entropy_download_seed		{Импортировать файл энтропии EmberBSD}
message entropy_retry			{Проверить снова}

message entropy_enter_manual1
{Введите одну строку случайных символов.}

message entropy_enter_manual2
{Строка должна содержать не менее 256 бит энтропии. Подойдут, например,
256 бросков монеты, 100 бросков шестигранной кости или 64 случайные
шестнадцатеричные цифры. Если можно скопировать данные с другого
компьютера с надёжным источником энтропии, выполните на нём команду:}

message entropy_enter_manual3
{Установщик примет любую строку и посчитает, что в ней не менее
256 бит энтропии. Если энтропии меньше, безопасность установленной
системы может пострадать.}

message entropy_select_file
{Выберите способ передачи файла со случайными данными на этот компьютер:}

message entropy_add_download_ftp
{Скачать по FTP}

message entropy_add_download_http
{Скачать по HTTP}

message download_entropy
{Начать загрузку}

message entropy_add_nfs
{Загрузить из общего каталога NFS}

message entropy_add_local
{Загрузить из локальной файловой системы, например с USB-носителя}

message entropy_file
{Путь к файлу}

message load_entropy
{Загрузить случайные данные}

message set_entropy_file
{Путь к файлу со случайными данными}

/* Called with:				Example
 *  $0 = content of file		NetBSD entropy seed file
 */
message entropy_via_nfs
{Укажите сервер, общий каталог и путь к файлу с данными ($0).}

/* Called with:				Example
 *  $0 = content of file		NetBSD entropy seed file
 */
message entropy_via_download
{Из-за нехватки энтропии криптографические операции уязвимы
к повторной передаче записанного трафика.
Используйте только доверенные локальные сети.}

message entropy_data
{двоичный файл со случайными данными}

message entropy_data_hdr
{Чтобы создать файл со случайными данными, выполните эту команду
в системе с криптографически стойким генератором:}

message entropy_seed
{файл энтропии EmberBSD}

message entropy_seed_hdr
{Чтобы сохранить снимок энтропии, выполните эту команду в системе
EmberBSD с криптографически стойким генератором:}

message entropy_path_and_file
{Путь и имя файла}

message entropy_localfs
{Укажите несмонтированное локальное устройство и каталог на нём,
где хранятся случайные данные.}
