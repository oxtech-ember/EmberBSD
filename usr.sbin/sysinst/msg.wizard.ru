/* SPDX-License-Identifier: BSD-2-Clause */

message w_resize {Увеличьте терминал до 80 столбцов и 25 строк. Esc: назад.}
message w_writing {Идёт запись на диск.}
message w_continue_review {Проверить настройки}
message w_source_title {Выберите источник установки}
message w_graphics_title {Выберите графическую среду}
message w_intro_hint {Выберите язык установщика.}
message w_disk_hint {Выберите диск. Проверьте модель и объём.}
message w_source_hint {Выберите образ USB или скачайте подходящую сборку.}
message w_system_hint {Выберите готовый набор или отдельные компоненты.}
message w_settings_hint {Настройте систему для первого запуска.}
message w_review_hint {Проверьте диск и предстоящие изменения.}
message w_base_no_x {Система и средства разработки без X11.}
message w_minimal_hint {Система с минимумом инструментов.}
message w_custom_hint {Выбор отдельных наборов.}
message w_base_with_x {Система, средства разработки, X11 и рабочий стол.}
message w_plasma_ssh {Экспериментальный KDE Plasma. SSH включён.}
message w_xfce_ssh {XFCE с настройкой Wi-Fi. SSH включён.}
message w_console_ssh {Настройка Wi-Fi в консоли. SSH включён.}
message w_optional_desktop {Дополнительно. Устанавливается вместе с системой.}
message w_console_hint {Консольная система без рабочего стола.}
message w_xfce_hint {Рабочий стол X11 и настройка Wi-Fi.}
message w_plasma_hint {Пробный Wayland. Нужен подходящий комплект.}
message w_desktop_verify {Пакеты рабочего стола проверяются до записи.}
message w_root_password {Пароль root      после копирования}
message w_source_offline {Установка без подключения к сети.}
message w_source_url_hint {Укажите URL подходящей сборки.}
message w_custom_action {[ Другой сервер и путь к сборке ]}
message w_log_action {[ Журнал последних команд ]}
message w_back_button {[ Назад ]}
message w_continue_button {[ Далее ]}
message w_boot_media {Загрузочный носитель. Установка недоступна.}
message w_target_disk {Диск для установки}
message w_auto_layout {Разметка   автоматически (GPT)}
message w_advanced_partition {[ A: Расширенная разметка ]}
message w_erase_warning {После подтверждения данные на диске будут удалены.}
message w_clear_field {Ctrl-U: очистить поле}
message w_install_label {УСТАНОВКА}
message w_welcome {Добро пожаловать в программу установки.}
message w_welcome_hint {Укажите настройки и проверьте изменения.}
message w_start_button {[ Начать установку ]}
message w_advanced_button {[ A: Восстановление и настройки ]}
message w_welcome_keys {Enter Начать    A Настройки    Q Выход}
message w_disk_title {Куда установить EmberBSD?}
message w_usb_option {Загрузочный USB или образ}
message w_net_option {Сервер EmberBSD по сети}
message w_custom_option {Другой сервер и путь к сборке}
message w_log_option {Журнал последних команд}
message w_back {Назад}
message w_source_return {Вернуться к выбору источника}
message w_log_title {Сведения о последних командах}
message w_url_title {URL каталога неизменяемой сборки}
message w_network_error {Проверьте URL, сеть и поддержку сертификатов HTTPS.}
message w_guided_required {Для этого образа выберите пошаговую установку.}
message w_runtime_progress {Установка системных библиотек}
message w_source_progress {Проверка источника перед записью на диск}
message w_source_error {Проверка сборки не прошла. Смените источник или повторите.}
message w_computer_label {Имя компьютера  %s}
message w_timezone_label {Часовой пояс    %s}
message w_network_label {Сеть            %s}
message w_network_configured {настроена}
message w_network_optional {для USB необязательна}
message w_account_label {Пользователь    %s}
message w_account_empty {только root в консоли}
message w_settings_title {Настройте систему}
message w_hostname_title {Имя узла (строчные латинские буквы, цифры, дефис)}
message w_hostname_error {Укажите допустимое имя узла в нижнем регистре.}
message w_timezone_title {Выберите часовой пояс}
message w_username_title {Имя пользователя (пусто: только root в консоли)}
message w_username_error {Укажите новое имя в нижнем регистре без системных имён.}
message w_review_title {Готово к установке}
message w_review_target {Диск          %s}
message w_review_layout {Разметка      %s}
message w_review_omitted {Пропущено наборов совместимости: %u}
message w_review_source_net {Источник      %s / %s}
message w_review_source_usb {Источник      USB или образ установки}
message w_review_build {Сборка        %s}
message w_review_system {Система       %s}
message w_review_plasma {Рабочий стол  KDE Plasma (пробный)}
message w_review_xfce {Рабочий стол  XFCE с настройкой Wi-Fi}
message w_review_console {Рабочий стол  отсутствует, Wi-Fi в консоли}
message w_review_computer {Компьютер     %s}
message w_review_user {%s / пользователь: %s}
message w_none_lower {нет}
message w_erase_caps {ВСЕ ДАННЫЕ НА ВЫБРАННОМ ДИСКЕ БУДУТ УДАЛЕНЫ.}
message w_install_action {[ I: Установить ]}
message w_review_keys {I Установить    Esc Назад    Пароли после копирования.}
message w_console_option {Без рабочего стола, только консоль}
message w_xfce_option {XFCE с настройкой Wi-Fi}
message w_plasma_option {KDE Plasma (пробный)}
message w_graphics_button {[ Графика: %s ]}
message w_none_upper {Нет}
message w_standard_option {Стандартная система}
message w_minimal_option {Минимальная система}
message w_custom_components {Выбор компонентов}
message w_system_title {Выберите систему и графическую среду}
message w_profile_standard {Стандартная}
message w_profile_standard_no_x {Стандартная без X11}
message w_profile_minimal {Минимальная}
message w_profile_custom {Выборочная}
message w_progress_installing {Установка EmberBSD}
message w_progress_preparing {Подготовка установки}
message w_progress_checking {Проверка источника установки}
message w_progress_log {Подробности в /tmp/sysinst.log.}
message w_progress_keep {Оставьте источник установки подключённым.}
message w_finish {Завершить установку}
message w_advanced_settings {Расширенные настройки}
message w_apply_settings {Применение настроек системы}
message w_finished_title {Система скопирована и настроена}
message w_language_title {Язык и клавиатура}
message w_step {ШАГ %d ИЗ 6}
message w_step_lang {ЯЗЫК}
message w_step_disk {ДИСК}
message w_step_source {ИСТОЧНИК}
message w_step_system {СИСТЕМА}
message w_step_settings {НАСТРОЙКИ}
message w_step_review {ПРОВЕРКА}
message w_no_writes {Данные на диске пока не изменены.}
message w_navigation {Tab Переход    Стрелки Выбор    Enter Далее    Esc Назад}
message w_build {Сборка: %s}

message w_keyboard_title {Раскладка клавиатуры}
message w_keyboard_hint {Выберите раскладку клавиатуры.}
message w_KB_USER {Пользовательская}
message w_KB_US {Английская (США)}
message w_KB_UK {Английская (Великобритания)}
message w_KB_BE {Бельгийская}
message w_KB_BR {Бразильская}
message w_KB_CF {Французская (Канада)}
message w_KB_CZ {Чешская}
message w_KB_DK {Датская}
message w_KB_NL {Нидерландская}
message w_KB_EE {Эстонская}
message w_KB_FI {Финская}
message w_KB_FR {Французская (AZERTY)}
message w_KB_BEPO {Французская (BEPO)}
message w_KB_DE {Немецкая (QWERTZ)}
message w_KB_NEO {Немецкая (Neo 2)}
message w_KB_GR {Греческая}
message w_KB_HU {Венгерская}
message w_KB_IS {Исландская}
message w_KB_IT {Итальянская}
message w_KB_JP {Японская}
message w_KB_LA {Латиноамериканская}
message w_KB_NO {Норвежская}
message w_KB_PL {Польская}
message w_KB_PT {Португальская}
message w_KB_RU {Русская}
message w_KB_ES {Испанская}
message w_KB_SV {Шведская}
message w_KB_SF {Французская (Швейцария)}
message w_KB_SG {Немецкая (Швейцария)}
message w_KB_TR {Турецкая (Q)}
message w_KB_UA {Украинская}
message w_KB_US_COLEMAK {Английская (США, Colemak)}
message w_KB_US_DVORAK {Английская (США, Dvorak)}
message w_filesystem_progress {Запись разделов и создание файловых систем}
message w_set_checksum_failed {Не совпала контрольная сумма набора. Выберите источник этой сборки.}
message w_bootcode_missing {Не найден загрузочный файл %s}
message w_language_unavailable {Не удалось отобразить выбранный язык.}
