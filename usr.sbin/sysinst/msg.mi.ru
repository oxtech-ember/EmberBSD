/*	$NetBSD: msg.mi.en,v 1.54.2.4 2026/06/27 20:04:21 martin Exp $	*/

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

/* MI Message catalog -- Russian, machine independent */

message sysinst_message_language
{Russian}

message sysinst_message_locale
{ru_RU.UTF-8}

message	out_of_memory	{Недостаточно памяти!}
message Yes {Да}
message No {Нет}
message All {Все}
message Some {Часть}
message None {Нет}
message none {нет}
message OK {Готово}
message ok {готово}
message On {Вкл.}
message Off {Выкл.}
message unchanged {без изменений}
message Delete {Удалить?}

message install
{установить}

message reinstall
{переустановить наборы}

message upgrade
{обновить}

message hello
{EmberBSD/@@MACHINE@@ @@EMBER_VERSION@@
Сборка: @@BUILD@@

Это меню поможет установить EmberBSD на диск или обновить существующую систему.
В меню нажмите букву пункта (a, b, c, ...) или используйте Ctrl+N и Ctrl+P для перехода к следующему и предыдущему пункту. Можно также пользоваться стрелками, Page Up и Page Down.
Нажмите Enter, чтобы выбрать отмеченный пункт.
}

message thanks
{Спасибо, что пользуетесь EmberBSD!
}

message installusure
{Вы выбрали установку EmberBSD на диск. Она изменит данные на диске. Перед продолжением сохраните полную резервную копию. Установщик выполнит следующие действия:
  a) Разметит диск
  b) Создаст файловые системы BSD
  c) Загрузит и установит наборы системы
  d) Выполнит начальную настройку

После ввода параметров разделов можно выйти, пока изменения ещё не записаны.

Продолжить?
}

message upgradeusure
{Вы выбрали обновление EmberBSD на диске. Оно изменит данные на диске. Перед продолжением сохраните полную резервную копию.

Обновить EmberBSD? После этого подтверждения установщик начнёт изменять диски.
}

message reinstallusure
{Установщик загрузит и распакует наборы EmberBSD на размеченный загрузочный диск. Разметка, загрузочные блоки и сохранение существующей конфигурации в эту операцию не входят. Для этих действий выберите установку или обновление.

Систему нужно предварительно установить или обновить.

Переустановить наборы EmberBSD? После этого подтверждения установщик начнёт изменять диски.
}

message mount_failed
{Не удалось смонтировать %s. Продолжить?
}

message nodisk
{Подходящих дисков для EmberBSD нет. Установщик вернётся в исходное меню.
}

message onedisk
{Найден только один диск, %s. EmberBSD будет выбрана для операции "%s" на этом диске.
}

message ask_disk
{На каком диске выполнить действие "%s" для EmberBSD? Частые типы устройств:

  wd: SATA, ATA или IDE
  sd: SCSI или съёмный USB-диск
  ld: NVMe, например M.2, карта SD/MMC или виртуальный диск
}

message Available_disks
{Доступные диски}

message Available_wedges	{Найденные разделы wedge}

message heads
{головок}

message sectors
{секторов}

message mountpoint
{точка монтирования (или '-')}

message cylname
{цил.}

message secname
{сект.}

message megname
{МБ}

message gigname
{ГБ}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = partitioning scheme name	Guid Partition Table
 *  $2 = short version of $1		GPT
 *  $3 = disk size for NetBSD		3TB
 *  $4 = full install size min.		127M
 *  $5 = install with X min.		427M
 */
message	layout_prologue_none
{Настройте размеры разделов EmberBSD в редакторе или примите размеры и назначения разделов по умолчанию.}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = partitioning scheme name	Guid Partition Table
 *  $2 = short version of $1		GPT
 *  $3 = disk size for NetBSD		3TB
 *  $4 = full install size min.		127M
 *  $5 = install with X min.		427M
 */

message	layout_prologue_existing
{Можно настроить размеры разделов EmberBSD в редакторе. Чтобы заменить существующие разделы, удалите их и примените размеры по умолчанию.}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = partitioning scheme name	Guid Partition Table
 *  $2 = short version of $1		GPT
 *  $3 = disk size for NetBSD		3TB
 *  $4 = full install size min.		127M
 *  $5 = install with X min.		427M
 */
message layout_main
{

Далее можно изменить параметры разделов. Для EmberBSD на диске ($0) доступно $3. Для полной установки требуется не менее $4 без X и $5 с наборами X.}

message Choose_your_size_specifier
{При указании размеров в мегабайтах или гигабайтах установщик округляет границы разделов до цилиндров. Размер в секторах можно задать точнее. На большинстве дисков выравнивание по цилиндрам почти не помогает. Для очень старых дисков удобно задавать размеры, кратные размеру цилиндра.

Выберите единицу измерения}

message ptnsizes
{Настройте размеры системных разделов. По умолчанию всё пространство занимает корневая файловая система. Можно выделить отдельные файловые системы для /usr, /var и домашних каталогов /home. Свободное место получит раздел, отмеченный знаком '+'. }

/* Called with: 			Example
 *  $0 = list of marker explanations	'=' existining, '@' external
 */
message ptnsizes_markers		{Другие отметки раздела: $0.}
message ptnsizes_mark_existing		{'=' существующий}
message ptnsizes_mark_external		{'@' внешний}

message ptnheaders_size 	{Размер}
message ptnheaders_filesystem	{Файловая система}

message askfsmount
{Точка монтирования (пусто для отмены)?}

message askfssize
{Размер %s в %s?}

message askunits
{Единицы ввода (секторы/цилиндры/МБ/ГБ)}

message NetBSD_partition_cant_change
{Раздел NetBSD}

message Whole_disk_cant_change
{Весь диск}

message Boot_partition_cant_change
{Загрузочный раздел}

message add_another_ptn
{Добавить свой раздел}

/* Called with: 			Example
 *  $0 = free space			1.4
 *  $1 = size unit			GB
 */
message fssizesok
{Можно продолжить. Свободно $0 $1.}

/* Called with: 			Example
 *  $0 = missing space			1.4
 *  $1 = size unit			GB
 */
message fssizesbad
{Недостаточно места. Не хватает $0 $1!}

message startoutsidedisk
{Заданное начало раздела находится за пределами диска.
}

message endoutsidedisk
{Конец раздела выходит за пределы диска. Размер раздела уменьшен.}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = partitioning scheme name	Master Boot Record (MBR)
 *  $2 = short version of $1		MBR
 *  $3 = disk size			3TB
 *  $4 = size limit			2TB
 */
message toobigdisklabel
{
Диск ($0) размером $3 слишком велик для таблицы разделов $2 (максимум $4). Доступно только начало диска.
}

message cvtscheme_hdr		{Что сделать с существующими разделами?}
message cvtscheme_keep		{сохранить (использовать часть диска)}
message cvtscheme_delete	{удалить (все данные будут потеряны!)}
message cvtscheme_convert	{преобразовать в другую схему разметки}
message cvtscheme_abort		{прервать}
message cvtscheme_error
{Не удалось преобразовать все разделы}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = partitioning scheme name	BSD disklabel
 *  $2 = short version of $1		disklabel
 *  $3 = optional install flag          (I)nstall,
 *  $4 = additional flags description	(B)ootable
 *  $5 = total size			2TB
 *  $6 = free size			244MB
 */
message fspart
{Ниже разделы $2 для $0. Это последняя возможность изменить их. Флаги: $3(N)ewfs$4. Общий размер: $5, свободно: $6}

message ptnheaders_start	{Начало}
message ptnheaders_end		{Конец}
message ptnheaders_fstype	{Тип ФС}

message partition_sizes_ok
{Принять размеры разделов}

message edfspart
{Ниже текущие параметры раздела. Выберите поле для изменения:}

message ptn_newfs		{создать ФС}
message ptn_mount		{монтировать}
message ptn_mount_options	{параметры монтирования}
message ptn_mountpt		{точка монтирования}

message toggle
{Переключить}

message restore
{Восстановить исходные значения}

message Select_the_type
{Выберите тип}

message other_types
{другие типы}

/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = maximum allowed		4292098047
 *  $2 = size unit			MB
 */
message label_size_head
{Особые значения размера:
    -1: занять место до конца}

/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = maximum allowed		4292098047
 *  $2 = size unit			MB
 */
message label_size_part_hint
{$0: занять место до заданного раздела}


/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = maximum allowed		4292098047
 *  $2 = size unit			MB
 */
message label_size_tail			{Размер (макс. $1 $2)}

/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = valid free space shortcuts	f-h
 *  $2 = size unit			MB
 */
message label_offset_head
{Особые значения смещения:
    -1: начать с начала}

/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = valid free space shortcuts	f-h
 *  $2 = size unit			MB
 */
message label_offset_part_hint
{$0: начать с конца указанного раздела}

/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = valid free space shortcuts	f-h
 *  $2 = size unit			MB
 */
message label_offset_space_hint
{$1: начать с начала указанной свободной области}

/* Called with:				Example
 *  $0 = valid partition shortcuts	a-e
 *  $1 = valid free space shortcuts	f-h
 *  $2 = size unit			MB
 */
message label_offset_tail		{Начало ($2)}

message invalid_sector_number
{Неверный формат числа}

message packname
{Введите имя диска EmberBSD}

message lastchance
{Всё готово к установке EmberBSD на диск (%s). Запись ещё не началась. После подтверждения установщик изменит диск. Продолжить?
}

message disksetupdone
{Разметка завершена. Установщик записал метку целевого диска, создал файловые системы и проверил новые разделы.
}

message disksetupdoneupdate
{Разметка завершена. Установщик записал метку целевого диска и проверил выбранные новые разделы.
}

message openfail
{Не удалось открыть %s: %s.
}

/* Called with:				Example
 *  $0 = device name			/dev/wd0a
 *  $1 = mount path			/usr
 */
message mountfail
{Не удалось смонтировать устройство $0 в $1.
}

message extractcomplete
{Выбранные наборы EmberBSD-@@EMBER_VERSION@@ распакованы. Система может загружаться с выбранного диска. Осталось выполнить начальную настройку.
}

message instcomplete
{Установка EmberBSD-@@EMBER_VERSION@@ завершена. Система должна загрузиться с диска. Выполните завершающую настройку по документу INSTALL. В руководстве afterboot(8) перечислены проверки после первой загрузки. Проверьте настройки /etc/rc.conf. Значения по умолчанию находятся в /etc/defaults/rc.conf.
}

message upgrcomplete
{Обновление до EmberBSD-@@EMBER_VERSION@@ завершено. Настройте систему по документу INSTALL. Проверьте руководство afterboot(8): с предыдущего обновления могли появиться новые пункты.
}


message unpackcomplete
{Дополнительные наборы EmberBSD-@@EMBER_VERSION@@ распакованы. Проверьте систему по документу INSTALL и руководству afterboot(8). Если распакован набор etc, настройте /etc/rc.conf для многопользовательского режима. Установите rc_configured=YES вместо rc_configured=NO.
}

message distmedium
{Выберите загрузочный USB или образ с наборами. Используйте CDN EmberBSD после его публикации. Для установки по сети нужно подключение. В дополнительных источниках можно указать пути вручную.

Выбрано наборов: %d. Обработано: %d. Следующий: %s.

}

message distset
{EmberBSD состоит из установочных наборов. Обязательные наборы нужны любой системе. Можно установить только базовые наборы, все наборы или выбрать их вручную.
}

/* Called with: 			Example
 *  $0 = sets suffix			.tgz
 *  $1 = URL protocol used		ftp
 */
message ftpsource
{Будут использованы следующие сервер $1, каталог, имя пользователя и пароль. Для пользователя "ftp" пароль не требуется.

}

message email
{адрес электронной почты}

message dev
{устройство}

/* Called with: 			Example
 *  $0 = sets suffix			.tgz
 */
message nfssource
{Введите узел NFS и каталог сервера с дистрибутивом. В каталоге должны быть файлы $0. Каталог должен монтироваться по NFS.

}

message floppysource
{Введите устройство дискеты и каталог на целевой файловой системе для копирования файлов. Наборы должны лежать в корне дискет.

}

/* Called with: 			Example
 *  $0 = sets suffix			.tgz
 */
message cdromsource
{Введите устройство установочного носителя и каталог с наборами $0.

}

message No_cd_found
{Установочный носитель с наборами не найден. Проверьте загрузочный USB или образ. Можно указать устройство и каталог в разделе дополнительных источников.
}

message abort_install
{Отменить установку}

message source_sel_retry
{Вернуться к выбору источника и повторить}

message Available_cds
{Доступные установочные носители}

message ask_cd
{Выберите установочный носитель с наборами.}

message cd_path_not_found
{В исходном каталоге нет установочных наборов. Проверьте устройство и каталог на установочном носителе.}

/* Called with: 			Example
 *  $0 = sets suffix			.tgz
 */
message localfssource
{Введите несмонтированное локальное устройство и каталог на нём, где хранятся наборы. В каталоге должны быть файлы $0.

}

/* Called with: 			Example
 *  $0 = sets suffix			.tgz
 */
message localdir
{Введите смонтированный локальный каталог с наборами. В каталоге должны быть файлы $0.

}

message filesys
{файловая система}

message nonet
{EmberBSD не нашла сетевых интерфейсов. Установщик вернётся в предыдущее меню.
}

message netup
{Активны сетевые интерфейсы: %s
Можно ли через один из них подключиться к нужному серверу?}

message asknetdev
{Какой сетевой интерфейс использовать?}

message netdevs
{Доступные интерфейсы}

message netinfo
{Введите параметры подключения к сети:

}

message net_domain
{Домен DNS}

message net_host
{Имя узла}

message net_ip
{Ваш адрес IPv4}

message net_srv_ip
{Адрес IPv4 сервера}

message net_mask
{Маска сети IPv4}

message net_namesrv
{Сервер DNS}

message net_defroute
{Шлюз IPv4}

message net_media
{Тип сетевого подключения (пусто для автовыбора)}

message net_ssid
{SSID сети Wi-Fi?}

message net_passphrase
{Пароль сети Wi-Fi?}

message netok
{Вы ввели следующие параметры.

  Домен DNS:          %s
  Имя узла:           %s
  Сервер DNS:         %s
  Основной интерфейс: %s
  Тип подключения:   %s
  Адрес узла:         %s
  Маска сети:         %s
  Шлюз IPv4:          %s
}

message netok_slip
{Проверьте введённые параметры.

  Домен DNS:          %s
  Имя узла:           %s
  Сервер DNS:         %s
  Основной интерфейс: %s
  Тип подключения:   %s
  Адрес узла:         %s
  Адрес сервера:      %s
  Маска сети:         %s
  Шлюз IPv4:          %s
}

message netokv6
{Автонастройка IPv6:   %s
}

message netok_ok
{Параметры верны?}

message wait_network
{
Ожидание подключения сетевого интерфейса.
}

message resolv
{Не удалось создать /etc/resolv.conf. Установка прервана.
}

/* Called with: 			Example
 *  $0 = target prefix			/target
 *  $1 = error message			No such file or directory
 */
message realdir
{Не удалось перейти в каталог $0: $1. Установка прервана.}

message delete_xfer_file
{Удалить после установки}

/* Called with: 			Example
 *  $0 = set name			base
 */
message notarfile
{Набор $0 отсутствует.}

.if HAVE_DVD_IMAGE
/* Called with: 			Example
 *  $0 = set name			base
 */
message opt_set_not_found
{Дополнительного набора "$0" нет на носителе. Установка продолжится. Набор можно добавить позже с образа или сервера EmberBSD той же сборки.

Дополнительные наборы:
  debug/debug32 - отладочные данные
  base32 - поддержка 32-разрядных программ
  test - программы автоматических проверок
  manhtml - страницы руководства в HTML

Состав установочных образов может отличаться. Для добавления компонентов используйте полный образ или сетевые наборы той же сборки.
}
.endif

message endtarok
{Все выбранные наборы успешно распакованы.}

message endtar
{Не удалось полностью распаковать наборы. Установка не завершена.

Выбрано наборов: %d. Не найдено: %d. Пропущено после ошибки: %d.
Попыток распаковки: %d, из них успешных: %d, с ошибками: %d.

Проверьте источник наборов. Их можно переустановить через главное меню.}

message abort_inst {Установка прервана.}
message abort_part {Разметка прервана.}

message abortinst
{Наборы не удалось загрузить. Установка прервана. Для продолжения потребуется ручная установка.
}

message abortupgr
{Наборы не удалось загрузить. Обновление прервано. Для продолжения потребуется ручное обновление.
}

message abortunpack
{Дополнительные наборы не удалось распаковать. Выберите другой источник и повторите попытку или продолжите вручную.
}

message createfstab
{Не удалось создать /mnt/etc/fstab. Установка прервана.
}


message noetcfstab
{На целевом диске %s нет /etc/fstab. Обновление прервано.
}

message badetcfstab
{Не удалось прочитать /etc/fstab на целевом диске %s. Обновление прервано.
}

message X_oldexists
{Не удалось сохранить %s/bin/X как %s/bin/X.old, поскольку на целевом диске уже есть %s/bin/X.old. Устраните конфликт перед продолжением. Откройте оболочку из меню утилит и проверьте %s/bin/X и %s/bin/X.old. Если %s/bin/X.old остался от завершённого обновления, удалите его командой rm -f %s/bin/X.old и начните снова. Если %s/bin/X.old остался от прерванного обновления, удалите %s/bin/X командой rm -f и переименуйте %s/bin/X.old в %s/bin/X.

Обновление прервано.}

message netnotup
{Не удалось настроить сеть. Шлюз или сервер DNS недоступен через ping. Повторить настройку? При выборе "Нет" можно продолжить или отказаться от установки.
}

message netnotup_continueanyway
{Продолжить установку, считая сеть доступной? При выборе "Нет" установка прервётся.
}

message makedev
{Создание файлов устройств...
}

/* Called with:				Example
 *  $0 = device name			/dev/rwd0a
 *  $1 = file system type		ffs
 *  $2 = error return code form fsck	8
 */
message badfs
{Устройство $0 не содержит файловую систему $1 или её проверка fsck завершилась ошибкой. Попробовать смонтировать? Код ошибки: $2.
}

message rootmissing
{В целевой корневой файловой системе отсутствует %s.
}

message badroot
{Целевая корневая файловая система не прошла начальную проверку. Убедитесь, что установлены все обязательные наборы.
}

message fd_type
{Тип файловой системы дискеты}

message fdnotfound
{На дискете не найден файл.
}

message fdremount
{Не удалось смонтировать дискету.
}

message fdmount
{Вставьте дискету с файлом "%s.%s". Если это последняя дискета набора, выберите "Набор загружен". Для возврата к выбору источника выберите "Прервать загрузку".
}

message mntnetconfig
{Параметры сети подходят для обычной работы этого компьютера? Записать их в /etc?}

message cur_distsets
{Ниже установочные наборы для этой операции.

}

message cur_distsets_header
{Установочный набор                Выбран
---------------------------------- --------
}

message set_base
{Базовая система}

message set_base32
{32-разрядные библиотеки совместимости}

message set_base64
{64-разрядные библиотеки совместимости}

message set_system
{Файлы настройки (/etc)}

message set_compiler
{Инструменты сборки}

message set_dtb
{Описания оборудования Devicetree}

message set_games
{Игры}

message set_gpufw
{Прошивки графических драйверов}

message set_man_pages
{Страницы руководства}

message set_man_pages_html
{Страницы руководства (HTML)}

message set_misc
{Разное}

message set_modules
{Модули ядра}

message set_rescue
{Средства восстановления}

message set_tests
{Программы проверок}

message set_text_tools
{Средства обработки текста}

message set_X11
{Наборы X11}

message set_X11_base
{Основные файлы и клиенты X11}

message set_X11_etc
{Настройка X11}

message set_X11_fonts
{Шрифты X11}

message set_X11_servers
{Серверы X11}

message set_X11_prog
{Средства разработки X11}

message set_source
{Исходники и отладочные данные}

message set_syssrc
{Исходники ядра}

message set_src
{Исходники базы}

message set_sharesrc
{Исходники общих данных}

message set_gnusrc
{Исходники GNU}

message set_xsrc
{Исходники X11}

message set_debug
{Отладочные символы}

message set_debug32
{Отладочные символы (32 бита)}

message set_debug64
{Отладочные символы (64 бита)}

message set_xdebug
{Отладочные символы X11}

message select_all
{Выбрать все эти наборы}

message select_none
{Снять выбор с этих наборов}

message install_selected_sets
{Установить выбранные наборы}

message tarerror
{Не удалось распаковать файл %s. Часть файлов не установлена, система будет неполной. Продолжить распаковку?}

/* Called with: 			Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message must_be_one_root
{Ровно один раздел должен монтироваться в '/'.}

/* Called with: 			Example
 *  $0 = first partition description	70 - 90 MB, MSDOS
 *  $1 = second partition description	80 - 1500 MB, 4.2BSD
 */
message partitions_overlap
{Разделы $0 и $1 перекрываются.}

message No_Bootcode
{Для типа корневой ФС нет загрузочного кода}

message cannot_ufs2_root
{Загрузчик этой платформы не поддерживает FFSv2 для корневой файловой системы.}

message edit_partitions_again
{

Можно исправить таблицу вручную или вернуться в главное меню. Снова открыть редактор разделов?}

/* Called with: 			Example
 *  $0 = missing file			/some/path
 */
message config_open_error
{Не удалось открыть файл настройки $0}

message choose_timezone
{Выберите часовой пояс и нажмите Enter. Для выхода нажмите x, затем Enter.

  По умолчанию: %s
  Выбран:       %s
  Местное время: %s %s
}

message tz_back
{К списку часовых поясов}

message swapactive
{На выбранном диске есть раздел подкачки. При нехватке памяти он может использоваться. Установщик отключит подкачку перед разметкой. Если после этого памяти не хватит, перезагрузитесь и повторите попытку.}

message swapdelfailed
{Не удалось отключить раздел подкачки на выбранном диске. Перезагрузитесь и повторите попытку.}

message rootpw
{Пароль root в новой системе ещё не настроен. Задать пароль root?}

message force_rootpw
{Пароль root в новой системе ещё не настроен.

Чтобы оставить его пустым, нажмите Enter.}

message rootsh
{Выберите оболочку пользователя root. По умолчанию используется /bin/sh.}

message no_root_fs
{
Не задана корневая файловая система. Укажите '/' как точку монтирования одного из разделов. Нажмите Enter для продолжения.
}

message slattach {
Введите флаги slattach
}

message Pick_an_option {Выберите параметр для включения или отключения.}
message Scripting {Запись команд}
message Logging {Ведение журнала}

message Status  {Состояние:}
message Command {Команда:}
message Running {Выполняется}
message Finished {Завершено}
message Command_failed {Команда завершилась ошибкой}
message Command_ended_on_signal {Команда прервана сигналом}

message NetBSD_VERSION_Install_System {Установщик EmberBSD-@@EMBER_VERSION@@}
message Exit_Install_System {Выйти из установщика}
message Install_NetBSD_to_hard_disk {Установить EmberBSD на диск}
message Upgrade_NetBSD_on_a_hard_disk {Обновить EmberBSD на диске}
message Re_install_sets_or_install_additional_sets {Переустановить или добавить наборы}
message Reboot_the_computer {Перезагрузить компьютер}
message Utility_menu {Утилиты}
message Config_menu {Настройка}
message exit_utility_menu {Назад в главное меню}
message exit_menu_generic {Выход}
message NetBSD_VERSION_Utilities {Утилиты EmberBSD-@@EMBER_VERSION@@}
message Run_bin_sh {Запустить /bin/sh}
message Set_timezone {Задать часовой пояс}
message Configure_network {Настроить сеть}
message Partition_a_disk {Разметить диск}
message Logging_functions {Ведение журнала}
message Halt_the_system {Остановить систему}
message yes_or_no {Да или нет?}
message Hit_enter_to_continue {Нажмите Enter для продолжения}
message Choose_your_installation {Выберите вариант установки}

/* Called with:				Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Keep_existing_partitions
{Использовать существующие разделы $1}

/* Called with:				Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Set_Sizes {Задать размеры разделов EmberBSD}

/* Called with:				Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Use_Default_Parts {Использовать размеры по умолчанию}

/* Called with:				Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Use_Empty_Parts {Задать разделы вручную}

/* Called with:				Example
 *  $0 = current partitioning name	Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Use_Different_Part_Scheme
{Удалить все разделы и сменить схему $1}

message Gigabytes {Гигабайты}
message Megabytes {Мегабайты}
message Bytes {Байты}
message Cylinders {Цилиндры}
message Sectors {Секторы}
message Select_medium {Источник установки}
message ftp {FTP}
message http {HTTP}
message https {HTTPS}
message nfs {NFS}
message cdrom {Загрузочный USB или образ}
message ember_cdn {EmberBSD CDN}
message additional_sources {Дополнительные источники}
message floppy {Дискета}
message local_fs {Несмонтированная ФС}
message local_dir {Локальный каталог}
message Select_your_distribution {Выберите состав наборов}
message Full_installation {Полная установка}
message Full_installation_nox {Установка без X11}
message Minimal_installation {Минимальная установка}
message Custom_installation {Выборочная установка}
message hidden {** скрыто **}
message Host {Сервер}
message Base_dir {Базовый каталог}
message Set_dir_bin {Каталог двоичных наборов}
message Set_dir_src {Каталог наборов исходников}
message Dist_postfix {Расширение файла}
message Xfer_dir {Каталог загрузки}
message transfer_method {Способ загрузки}
message User {Пользователь}
message Password {Пароль}
message Proxy {Прокси}
message Get_Distribution {Загрузить наборы}
message Continue {Продолжить}
message Prompt_Continue {Продолжить?}
message What_do_you_want_to_do {Выберите действие}
message Try_again {Повторить}
message Set_finished {Набор загружен}
message Skip_set {Пропустить набор}
message Skip_group {Пропустить группу наборов}
message Abandon {Отказаться от установки}
message Abort_fetch {Прервать загрузку}
message Device {Устройство}
message File_system {Файловая система}
message Select_DNS_server {Выберите сервер DNS}
message other {другое}
message Perform_autoconfiguration {Запустить автоматическую настройку?}
message Root_shell {Оболочка root}
message User_shell {Оболочка пользователя}
message Color_scheme {Цветовая схема}
message White_on_black {Белый на чёрном}
message Black_on_white {Чёрный на белом}
message White_on_blue {Белый на синем}
message Green_on_black {Зелёный на чёрном}

.if AOUT2ELF
message aoutfail
{Не удалось создать каталог для старых библиотек a.out. Смонтируйте все файловые системы и повторите обновление.}

message emulbackup
{Один из путей, /emul/aout или /emul, был символической ссылкой на несмонтированную файловую систему. Установщик добавил к его имени суффикс .old. После запуска обновлённой системы может потребоваться объединить новый /emul/aout со старым.
}
.endif

message oldsendmail
{В этом выпуске EmberBSD по умолчанию используется postfix. Файл /etc/mailer.conf всё ещё указывает на удалённый sendmail. Обновить /etc/mailer.conf для postfix автоматически? При выборе "Нет" настройте его вручную для доставки почты.}

message license
{Для использования сетевого интерфейса %s нужно принять лицензию из файла %s. Чтобы прочитать файл сейчас, нажмите Ctrl+Z. Для возврата введите fg.}

message binpkg
{Выберите сетевой источник двоичных пакетов. После загрузки системы команда pkgin позволит устанавливать и удалять пакеты.}

message pkgpath
{Для работы pkgin настройте репозиторий. Ниже сервер, каталог, имя пользователя и пароль. Для пользователя "ftp" пароль не нужен.

}
message rcconf_backup_failed {Не удалось сохранить резервную копию rc.conf. Продолжить?}
message rcconf_backup_succeeded {Резервная копия rc.conf сохранена в %s.}
message rcconf_restore_failed {Не удалось восстановить rc.conf из резервной копии.}
message rcconf_delete_failed {Не удалось удалить старую запись %s.}
message Pkg_dir {Каталог пакетов}
message configure_prior {настроить существующую установку}
message configure {настроить}
message change {изменить}
message password_set {пароль задан}
message YES {ДА}
message NO {НЕТ}
message DONE {ГОТОВО}
message abandoned {Отменено}
message empty {***ПУСТО***}
message timezone {Часовой пояс}
message change_rootpw {Изменить пароль root}
message enable_binpkg {Разрешить установку двоичных пакетов}
message enable_sshd {Включить сервер SSH (sshd)}
message enable_ntpd {Включить синхронизацию времени через ntpd}
message run_ntpdate {Включить установку времени по сети при загрузке (ntpdate)}
message enable_mdnsd {Включить многоадресный DNS (mDNS)}
message enable_xdm {Включить xdm (диспетчер входа X11)}
message enable_cgd {Включить cgd (шифрование дисков)}
message enable_lvm {Включить lvm (управление логическими томами)}
message enable_raid {Включить RAIDframe}
message add_a_user {Добавить пользователя}
message configmenu {Настройте нужные дополнительные параметры.}
message doneconfig {Завершить настройку}
message Install_pkgin {Установить pkgin и обновить список пакетов}
message binpkg_installed
{Система настроена на установку двоичных пакетов через pkgin.

Для установки пакета выполните от имени root:

pkgin install <имя_пакета>

Подробнее см. в руководстве pkgin(1).}
message Install_pkgsrc {Загрузить и распаковать pkgsrc}
message pkgsrc
{Для установки pkgsrc нужно получить архив по сети и распаковать его.
Ниже указаны узел, каталог, пользователь и пароль.
Для пользователя "ftp" пароль не нужен.

}
message Pkgsrc_dir {Каталог pkgsrc}
message get_pkgsrc {Загрузить и распаковать pkgsrc}
message retry_pkgsrc_network {Не удалось настроить сеть. Повторить?}
message quit_pkgsrc {Выйти из установки pkgsrc}
message quit_pkgs_install {Выйти из установки двоичных пакетов}
message pkgin_failed
{Установить pkgin не удалось. Возможно, нет двоичных пакетов.
Проверьте путь к пакетам и повторите попытку.}
message failed {Ошибка}

message askfsmountadv {Точка монтирования (или 'raid', 'cgd', 'lvm')?}
message partman {Расширенная разметка (программный RAID и др.)}
message editpart {Изменить разделы}
message selectwedge {Готовые разделы dk(4)}

message fremove {УДАЛИТЬ}
message remove {Удалить}
message add {Добавить}
message auto {авто}

message removepartswarn {Все разделы на диске будут удалены!}
message saveprompt {Сохранить изменения перед выходом?}
message cantsave {Не удалось сохранить изменения.}
message noroot {Корневой раздел не задан. Продолжить невозможно.
}

message addusername {Имя нового пользователя (до 8 символов)}
message addusertowheel {Добавить пользователя в группу wheel?
Он сможет стать суперпользователем с помощью 'su'.}

message Delete_partition
{Удалить раздел}

message No_filesystem_newfs
{На выбранном разделе нет рабочей файловой системы.
Создать её заново (отформатировать раздел)?}

message swap_display	{подкачка}

/* Called with: 			Example
 *  $0 = parent device name		sd0
 *  $1 = swap partition name		my_swap
 */
message Auto_add_swap_part
{На $0 найден раздел подкачки ($1). Использовать его?}

message parttype_disklabel {BSD disklabel}
message parttype_disklabel_short {disklabel}
/*
 * This is used on architectures with MBR above disklabel when there is
 * no MBR on a disk.
 */
message parttype_only_disklabel {disklabel (только NetBSD)}

message select_part_scheme
{На диске нет разметки. Выберите схему разметки.}

message select_other_partscheme
{Выберите другую схему разметки.}

message select_part_limit
{Некоторые схемы имеют предел размера и подходят только
для начальной области больших дисков. Предел указан ниже.}

/* Called with: 			Example
 *  $0 = device name			ld0
 *  $1 = size				3 TB
 */
message part_limit_disksize
{Размер устройства $0: $1.}

message size_limit	{Предел:}

message	addpart		{Добавить раздел}
message	nopart		{(раздел не задан)}
message	custom_type	{Неизвестный}

message dl_type_invalid	{Недопустимый код файловой системы (0 .. 255)}

message	cancel		{Отмена}

message	out_of_range	{Недопустимое значение}
message	invalid_guid	{Недопустимый GUID}

message	reedit_partitions	{Изменить снова}
message abort_installation	{Прервать установку}

message dl_get_custom_fstype {Код типа файловой системы (до 255)}

message err_too_many_partitions	{Слишком много разделов}

/* Called with: 			Example
 *  $0 = mount point			/home
 */
message	mp_already_exists	{$0 уже задан!}

message ptnsize_replace_existing
{Раздел уже существует. Чтобы изменить размер, удалите его
и создайте заново. Все данные раздела будут потеряны.
Удалить раздел и продолжить?}

message part_not_deletable	{Системный раздел, удаление запрещено}

message ptn_type		{тип}
message ptn_start		{начало}
message ptn_size		{размер}
message ptn_end			{конец}

message ptn_bsize		{размер блока}
message ptn_fsize		{размер фрагмента}
message ptn_isize		{средний размер файла}

/* Called with: 			Example
 *  $0 = avg file size in byte		1200
 */
message ptn_isize_bytes {$0 байт (для расчёта числа inode)}
message ptn_isize_dflt	{4 фрагмента}

message Select_file_system_block_size
{Выберите размер блока файловой системы}

message Select_file_system_fragment_size
{Выберите размер фрагмента файловой системы}

message ptn_isize_prompt
{средний размер файла (байт)}

message No_free_space {Нет свободного места}
message Invalid_numeric {Недопустимое число!}
message Too_large {Слишком большое значение!}

/* Called with:				Example
 *  $0 = start of free space		500
 *  $1 = end of free space		599
 *  $2 = size of free space		100
 *  $3 = unit in use			MB
 */
message free_space_line {Свободно с $0 по $1 $3 (размер $2 $3)
}

message	fs_type_ffsv2	{FFSv2}
message	fs_type_ffsv2ea	{FFSv2ea}
message	fs_type_ffs	{FFS}
message	fs_type_efi_sp	{Системный раздел EFI}
message fs_type_ext2old	{Linux Ext2 (старый)}
message	other_fs_type	{Другой тип}

message	editpack	{Изменить имя диска}
message	edit_disk_pack_hdr
{Имя задаётся произвольно и позволяет отличать диски.
Оно может использоваться при автоматическом создании разделов dk(4).

Введите имя диска}


/* Called with:				Example
 *  $0 = outer partitioning name	Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message reeditpart
{Снова изменить разделы $1?}


/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = outer partitioning name	Master Boot Record (MBR)
 *  $2 = inner partitioning name	BSD disklabel
 *  $3 = short version of $1		MBR
 *  $4 = short version of $2		disklabel
 *  $5 = size needed for NetBSD		250M
 *  $6 = size needed to build NetBSD	15G
 */
message fullpart
{EmberBSD будет установлена на диск $0. Для EmberBSD нужен
один раздел в таблице $1, который далее делится по схеме $2.
EmberBSD также может читать файловые системы других разделов $3.

Если выбрать "Использовать весь диск", все данные будут перезаписаны.
Один раздел $3 займёт весь диск. Для установки нескольких систем
измените таблицу $3 и создайте отдельный раздел для EmberBSD.

Для основной установки достаточно примерно $5. Оставьте место
для программ и пользовательских файлов. Для сборки самой EmberBSD
выделите не менее $6.}

message Select_your_choice
{Выберите действие:}

/* Called with:				Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Use_only_part_of_the_disk
{Изменить таблицу разделов $1}

/* Called with:				Example
 *  $0 = partitioning name		Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message Use_the_entire_disk
{Использовать весь диск}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = total disk size		3000 GB
 *  $2 = unallocated space		1.2 GB
 */
message part_header
{Общий размер $0: $1, доступно: $2}
message part_header_col_start	{Начало}
message part_header_col_size	{Размер}
message part_header_col_flag	{Флаг}

message Partition_table_ok
{Принять таблицу разделов}

message Dont_change
{Оставить как есть}
message Other_kind
{Другой}

/* Called with:				Example
 *  $0 = outer partitioning name	Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message nobsdpart
{В $1 нет раздела NetBSD.}

/* Called with:				Example
 *  $0 = outer partitioning name	Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message multbsdpart
{В $1 несколько разделов NetBSD.
Поставьте флаг установки на нужном разделе.}

message ovrwrite
{На диске есть раздел другой системы.
Перезаписать этот раздел для установки EmberBSD?
}

message Partition_OK
{Принять раздел}

/* Called with:				Example
 *  $0 = device name			wd0
 *  $1 = outer partitioning name	Master Boot Record (MBR)
 *  $2 = short version of $1		MBR
 *  $3 = other flag options		d = bootselect default, a = active
 */
message editparttable
{Текущая таблица $2 диска $0.
Флаги: (I) установка сюда$3. Выберите раздел для изменения:

}

message install_flag	{I}
message newfs_flag	{N}

message clone_flag	{C}
message clone_flag_desc	{, (C) копия}

message ptn_install	{установка}
message ptn_instflag_desc	{(I) установка,}

.if HAVE_GPT
message parttype_gpt {Таблица разделов GUID (GPT)}
message parttype_gpt_short {GPT}
.endif

message	ptn_label	{Метка}
message ptn_uuid	{UUID}
message	ptn_gpt_type	{Тип GPT}
message	ptn_boot	{Загрузка}

/* Called with:				Example
 *  $0 = outer partitioning name	Master Boot Record (MBR)
 *  $1 = short version of $0		MBR
 */
message use_partitions_anyway
{Всё равно использовать разделы}

.if HAVE_GPT
message	gpt_flags	{B}
message	gpt_flag_desc	{, (B) загрузочный}
.endif

/* Called with:				Example
 *  $0 = file system type		FFSv2
 */
message size_ptn_not_mounted		{(Прочее: $0)}

message running_system			{текущая система}

message clone_from_elsewhere		{Копировать внешние разделы}
message select_foreign_part
{Выберите внешний раздел-источник:}
message select_source_hdr
{Выбранные разделы-источники:}
message clone_with_data			{Копировать с данными}
message	select_source_add		{Добавить ещё раздел}
message clone_target_end		{Добавить в конец}
message clone_target_hdr
{Вставить копии разделов перед:}
message clone_target_disp		{копии разделов}
message clone_src_done
{Принять источники и выбрать место назначения}

message network_ok
{Сеть работает. Использовать её без дополнительной настройки?}

message todr_old
{Часы показывают неверное время!}

message setdatetime
{Установить дату и время}

message time_ok
{Сохранить выбранные дату и время}

/* Called with:				Example
 *  $0 = header message			The clock is off!
 *  $1 = current date/time string	Sun, 12 Apr 2026 21:04:50
 */
message date_and_time_hdr
{$0

Введите дату и время.

Текущий выбор: $1


}

message year {Год}
message month {Месяц (1-12)}
message day {День (1-31)}
message hour {Час (0-23)}
message minute {Минута (0-59)}

.if HAVE_GPT
message resize_gpt
{Диск больше размера, указанного в GPT. Исправить?}
.endif
