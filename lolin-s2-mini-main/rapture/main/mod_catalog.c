/* Module catalog for the app's editor (generated from mod_catalog.py rules; edit here). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "mod.h"

static const char CATALOG[] =
    "[{\"type\":\"channel\",\"name\":\"Канал\",\"icon\":\"toggle_on\",\"desc\":\"Нагрузка с ручным управл"
    "ением, таймером и расписанием; приоритет решает, что отключится при просадке напряжения. Выход «on» "
    "привяжите к сигналу с пинами.\",\"params\":[{\"key\":\"priority\",\"label\":\"Приоритет\",\"kind\":\""
    "enum\",\"default\":\"low\",\"options\":[[\"low\",\"Низкий: отключается первым\"],[\"high\",\"Высокий"
    ": при сильной просадке\"],[\"absolute\",\"Абсолютный: никогда\"]]},{\"key\":\"shed\",\"label\":\"Мод"
    "уль отключения нагрузки\",\"kind\":\"module\",\"filter\":\"shedding\"},{\"key\":\"start\",\"label\":"
    "\"После включения питания\",\"kind\":\"enum\",\"default\":\"last\",\"options\":[[\"last\",\"как было"
    "\"],[\"off\",\"выключен\"],[\"on\",\"включён\"]]},{\"key\":\"schedule.enabled\",\"label\":\"Расписан"
    "ие\",\"kind\":\"bool\",\"default\":false},{\"key\":\"schedule.on\",\"label\":\"Включать в\",\"kind\""
    ":\"time\",\"default\":\"08:00\"},{\"key\":\"schedule.off\",\"label\":\"Выключать в\",\"kind\":\"time"
    "\",\"default\":\"20:00\"}],\"outs\":[{\"name\":\"on\",\"label\":\"Включён (с учётом отключения)\",\""
    "value\":false},{\"name\":\"requested\",\"label\":\"Запрошен\",\"value\":false},{\"name\":\"manual\","
    "\"label\":\"Ручное состояние\",\"value\":false},{\"name\":\"shed\",\"label\":\"Отключён по напряжени"
    "ю\",\"value\":false},{\"name\":\"timer_left_s\",\"label\":\"Таймер, с\",\"value\":true}],\"actions\""
    ":[{\"name\":\"on\",\"label\":\"Включить\"},{\"name\":\"off\",\"label\":\"Выключить\"},{\"name\":\"to"
    "ggle\",\"label\":\"Переключить\"},{\"name\":\"timer\",\"label\":\"Таймер\",\"args\":[{\"key\":\"seco"
    "nds\",\"label\":\"Секунд\",\"kind\":\"int\",\"default\":1800}]}]},{\"type\":\"shedding\",\"name\":\""
    "Отключение нагрузки\",\"icon\":\"battery_alert\",\"desc\":\"Следит за напряжением: ниже «низкого» по"
    "рога отключает каналы с низким приоритетом, ниже «высокого» — и с высоким. Возврат выше порога + гис"
    "терезис.\",\"params\":[{\"key\":\"source\",\"label\":\"Напряжение (сигнал-число)\",\"kind\":\"signal"
    "\",\"filter\":\"value\"},{\"key\":\"low\",\"label\":\"Низкий порог\",\"kind\":\"float\",\"unit\":\"В"
    "\",\"default\":12.0,\"help\":\"0 = выкл\"},{\"key\":\"high\",\"label\":\"Высокий порог (ниже низкого"
    ")\",\"kind\":\"float\",\"unit\":\"В\",\"default\":11.5,\"help\":\"0 = выкл\"},{\"key\":\"hyst\",\"la"
    "bel\":\"Гистерезис\",\"kind\":\"float\",\"unit\":\"В\",\"default\":0.5},{\"key\":\"delay_ms\",\"labe"
    "l\":\"Задержка\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":10000}],\"outs\":[{\"name\":\"level\","
    "\"label\":\"Уровень 0/1/2\",\"value\":true},{\"name\":\"low\",\"label\":\"Отключены низкие\",\"value"
    "\":false},{\"name\":\"high\",\"label\":\"Отключены высокие\",\"value\":false},{\"name\":\"value\",\""
    "label\":\"Напряжение\",\"value\":true}],\"actions\":[]},{\"type\":\"button\",\"name\":\"Кнопка → дей"
    "ствие\",\"icon\":\"touch_app\",\"desc\":\"При нажатии (сигнал вкл/выкл переходит в «вкл») выполняет "
    "действие над каналом или ручным сигналом.\",\"params\":[{\"key\":\"input\",\"label\":\"Кнопка (сигна"
    "л)\",\"kind\":\"signal\",\"filter\":\"bool\"},{\"key\":\"action\",\"label\":\"Действие\",\"kind\":\""
    "enum\",\"default\":\"toggle\",\"options\":[[\"toggle\",\"переключить\"],[\"on\",\"включить\"],[\"off"
    "\",\"выключить\"],[\"timer\",\"таймер канала\"],[\"all_off\",\"выключить все каналы\"]]},{\"key\":\""
    "target\",\"label\":\"Что\",\"kind\":\"target\"},{\"key\":\"minutes\",\"label\":\"Минут для таймера\""
    ",\"kind\":\"float\",\"default\":30}],\"outs\":[{\"name\":\"pressed\",\"label\":\"Нажата\",\"value\":"
    "false},{\"name\":\"presses\",\"label\":\"Нажатий\",\"value\":true}],\"actions\":[{\"name\":\"press\""
    ",\"label\":\"Нажать\"}]},{\"type\":\"logic\",\"name\":\"Логика\",\"icon\":\"account_tree\",\"desc\":"
    "\"Объединяет сигналы: И, ИЛИ, исключающее ИЛИ, НЕ.\",\"params\":[{\"key\":\"op\",\"label\":\"Операци"
    "я\",\"kind\":\"enum\",\"default\":\"and\",\"options\":[[\"and\",\"И (все вкл)\"],[\"or\",\"ИЛИ (любо"
    "й вкл)\"],[\"xor\",\"исключающее ИЛИ\"],[\"nand\",\"И-НЕ\"],[\"nor\",\"ИЛИ-НЕ\"],[\"not\",\"НЕ (все "
    "выкл)\"]]},{\"key\":\"inputs\",\"label\":\"Входы\",\"kind\":\"signals\",\"filter\":\"bool\"}],\"outs"
    "\":[{\"name\":\"out\",\"label\":\"Результат\",\"value\":false}],\"actions\":[]},{\"type\":\"delay\","
    "\"name\":\"Задержка\",\"icon\":\"timer\",\"desc\":\"Повторяет входной сигнал с задержкой включения и"
    "/или выключения (антидребезг, «выключить через 5 минут после…»).\",\"params\":[{\"key\":\"input\",\""
    "label\":\"Вход\",\"kind\":\"signal\",\"filter\":\"bool\"},{\"key\":\"on_ms\",\"label\":\"Задержка вк"
    "лючения\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":0},{\"key\":\"off_ms\",\"label\":\"Задержка в"
    "ыключения\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":0}],\"outs\":[{\"name\":\"out\",\"label\":\""
    "Выход\",\"value\":false}],\"actions\":[]},{\"type\":\"pump_guard\",\"name\":\"Защита насоса (ULP)\","
    "\"icon\":\"water_drop\",\"desc\":\"Защита от сухого хода в сопроцессоре ULP: работает даже при перез"
    "агрузке и обновлении. Питание → насос вкл; нет давления дольше проверки → выкл; пауза → снова пуск ("
    "0 = ждать кнопку). Пины — только RTC (GPIO1–18, 21) и не заняты другими.\",\"params\":[{\"key\":\"pu"
    "mp\",\"label\":\"Выход насоса / реле\",\"kind\":\"gpio\",\"role\":\"ulp\"},{\"key\":\"pressure\",\"l"
    "abel\":\"Вход давления\",\"kind\":\"gpio\",\"role\":\"ulp\",\"help\":\"0 = нет\"},{\"key\":\"button\""
    ",\"label\":\"Кнопка пуска\",\"kind\":\"gpio\",\"role\":\"ulp\",\"help\":\"0 = нет\"},{\"key\":\"stat"
    "e\",\"label\":\"Вход состояния\",\"kind\":\"gpio\",\"role\":\"ulp\",\"help\":\"0 = нет\"},{\"key\":\""
    "pressure_active_high\",\"label\":\"Давление есть при 1\",\"kind\":\"bool\",\"default\":false},{\"key"
    "\":\"button_active_high\",\"label\":\"Кнопка нажата при 1\",\"kind\":\"bool\",\"default\":false},{\""
    "key\":\"state_active_high\",\"label\":\"Состояние активно при 1\",\"kind\":\"bool\",\"default\":fals"
    "e},{\"key\":\"pump_active_low\",\"label\":\"Насос включается нулём\",\"kind\":\"bool\",\"default\":f"
    "alse},{\"key\":\"pull.pressure\",\"label\":\"Подтяжка давления\",\"kind\":\"enum\",\"default\":\"up\""
    ",\"options\":[[\"up\",\"к +3,3 В\"],[\"down\",\"к GND\"],[\"none\",\"без подтяжки\"]]},{\"key\":\"pu"
    "ll.button\",\"label\":\"Подтяжка кнопки\",\"kind\":\"enum\",\"default\":\"up\",\"options\":[[\"up\","
    "\"к +3,3 В\"],[\"down\",\"к GND\"],[\"none\",\"без подтяжки\"]]},{\"key\":\"pull.state\",\"label\":\""
    "Подтяжка состояния\",\"kind\":\"enum\",\"default\":\"up\",\"options\":[[\"up\",\"к +3,3 В\"],[\"down"
    "\",\"к GND\"],[\"none\",\"без подтяжки\"]]},{\"key\":\"mode\",\"label\":\"Режим\",\"kind\":\"enum\","
    "\"default\":\"auto\",\"options\":[[\"auto\",\"Авто\"],[\"off\",\"Выкл (пуск запрещён)\"]]},{\"key\":"
    "\"check_s\",\"label\":\"Нет давления дольше → выкл\",\"kind\":\"int\",\"unit\":\"с\",\"default\":60}"
    ",{\"key\":\"pause_s\",\"label\":\"Пауза перед повторным пуском\",\"kind\":\"int\",\"unit\":\"с\",\"d"
    "efault\":1800,\"help\":\"0 = ждать кнопку\"},{\"key\":\"max_run_s\",\"label\":\"Максимум работы\",\""
    "kind\":\"int\",\"unit\":\"с\",\"default\":0,\"help\":\"0 = без ограничения\"},{\"key\":\"debounce_ms"
    "\",\"label\":\"Антидребезг входов\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":300},{\"key\":\"lev"
    "el.signal\",\"label\":\"Низкий уровень: сигнал-число\",\"kind\":\"signal\",\"filter\":\"value\"},{\""
    "key\":\"level.min\",\"label\":\"Ниже этого → выкл\",\"kind\":\"float\",\"default\":0,\"help\":\"0 = "
    "выкл; пока ниже, пауза не истекает (насос ждёт уровень, потом всю паузу)\"},{\"key\":\"level.delay_s"
    "\",\"label\":\"…дольше\",\"kind\":\"float\",\"unit\":\"с\",\"default\":5}],\"outs\":[{\"name\":\"on\""
    ",\"label\":\"Насос включён\",\"value\":false},{\"name\":\"pressure\",\"label\":\"Давление есть\",\"v"
    "alue\":false},{\"name\":\"button\",\"label\":\"Кнопка нажата\",\"value\":false},{\"name\":\"state\","
    "\"label\":\"Вход состояния\",\"value\":false},{\"name\":\"running\",\"label\":\"Работает\",\"value\""
    ":false},{\"name\":\"stopped\",\"label\":\"Остановлен\",\"value\":false},{\"name\":\"mode_auto\",\"la"
    "bel\":\"Режим авто\",\"value\":false},{\"name\":\"alive\",\"label\":\"ULP работает\",\"value\":false"
    "},{\"name\":\"low_level\",\"label\":\"Низкий уровень\",\"value\":false},{\"name\":\"shutdown_in_s\","
    "\"label\":\"До отключения, с\",\"value\":true},{\"name\":\"pause_left_s\",\"label\":\"До повторного "
    "пуска, с\",\"value\":true},{\"name\":\"phase_s\",\"label\":\"В текущей фазе, с\",\"value\":true},{\""
    "name\":\"starts\",\"label\":\"Пусков\",\"value\":true},{\"name\":\"dry_count\",\"label\":\"Отключени"
    "й без давления\",\"value\":true},{\"name\":\"low_count\",\"label\":\"Отключений по уровню\",\"value\""
    ":true},{\"name\":\"total_on_h\",\"label\":\"Наработка, ч\",\"value\":true}],\"actions\":[{\"name\":\""
    "start\",\"label\":\"Пуск\"},{\"name\":\"stop\",\"label\":\"Стоп\"},{\"name\":\"auto\",\"label\":\"Ав"
    "то\"},{\"name\":\"off\",\"label\":\"Выкл\"}]},{\"type\":\"inverter\",\"name\":\"Инвертор PI18\",\"ic"
    "on\":\"solar_power\",\"desc\":\"Гибридный инвертор (Easun / MPP Solar / Voltronic) по COM-порту чере"
    "з преобразователь RS232, встроенный симулятор или пакеты с другой платы, к которой инвертор подключё"
    "н по UART. Разбирает состояние, режим, аварии, настройки, флаги и прошивку.\",\"params\":[{\"key\":\""
    "mode\",\"label\":\"Режим\",\"kind\":\"enum\",\"default\":\"sim\",\"options\":[[\"sim\",\"Симулятор\""
    "],[\"uart\",\"COM-порт\"],[\"remote\",\"Пакеты с другой платы\"],[\"off\",\"Выкл\"]]},{\"key\":\"uar"
    "t\",\"label\":\"COM-порт (пин UART)\",\"kind\":\"uart\",\"help\":\"для режима «COM-порт»\"},{\"key\""
    ":\"board\",\"label\":\"Плата с инвертором на UART\",\"kind\":\"board\",\"help\":\"для режима «Пакеты"
    " с другой платы»; пока только в одной сети Wi-Fi\"},{\"key\":\"signal\",\"label\":\"Её сигнал «пакет"
    "» (ID)\",\"kind\":\"remote_signal\",\"help\":\"сигнал из выхода «Принятый пакет» её модуля инвертора"
    " (обычно inv_packet)\"},{\"key\":\"poll\",\"label\":\"Опрашивать (выкл = только слушать)\",\"kind\":"
    "\"bool\",\"default\":true},{\"key\":\"interval_ms\",\"label\":\"Период опроса\",\"kind\":\"int\",\"u"
    "nit\":\"мс\",\"default\":5000},{\"key\":\"check_crc\",\"label\":\"Проверять CRC\",\"kind\":\"bool\","
    "\"default\":true},{\"key\":\"feed_grid\",\"label\":\"Гибрид: излишки в сеть\",\"kind\":\"bool\",\"de"
    "fault\":true},{\"key\":\"rated_va\",\"label\":\"Мощность инвертора\",\"kind\":\"int\",\"unit\":\"ВА\""
    ",\"default\":5000}],\"outs\":[{\"name\":\"frames\",\"label\":\"Декодировано пакетов\",\"value\":true"
    "},{\"name\":\"grid_ok\",\"label\":\"Сеть подключена\",\"value\":false},{\"name\":\"export\",\"label\""
    ":\"Отдаёт в сеть\",\"value\":false},{\"name\":\"import\",\"label\":\"Берёт из сети\",\"value\":false"
    "},{\"name\":\"pv_w\",\"label\":\"Солнце, Вт\",\"value\":true},{\"name\":\"pv_v\",\"label\":\"Панели,"
    " В\",\"value\":true},{\"name\":\"grid_v\",\"label\":\"Сеть, В\",\"value\":true},{\"name\":\"grid_hz\""
    ",\"label\":\"Сеть, Гц\",\"value\":true},{\"name\":\"out_w\",\"label\":\"Нагрузка, Вт\",\"value\":tru"
    "e},{\"name\":\"out_va\",\"label\":\"Нагрузка, ВА\",\"value\":true},{\"name\":\"out_v\",\"label\":\"В"
    "ыход, В\",\"value\":true},{\"name\":\"out_hz\",\"label\":\"Выход, Гц\",\"value\":true},{\"name\":\"l"
    "oad_pct\",\"label\":\"Загрузка, %\",\"value\":true},{\"name\":\"bat_v\",\"label\":\"Батарея, В\",\"v"
    "alue\":true},{\"name\":\"bat_chg_a\",\"label\":\"Заряд, А\",\"value\":true},{\"name\":\"bat_dis_a\","
    "\"label\":\"Разряд, А\",\"value\":true},{\"name\":\"bat_cap\",\"label\":\"Батарея, %\",\"value\":tru"
    "e},{\"name\":\"temp\",\"label\":\"Температура, °C\",\"value\":true},{\"name\":\"packet\",\"label\":\""
    "Принятый пакет (сырой, байт в байт)\",\"value\":true},{\"name\":\"pv2_w\",\"label\":\"PV2, Вт\",\"va"
    "lue\":true},{\"name\":\"pv2_v\",\"label\":\"PV2, В\",\"value\":true},{\"name\":\"temp_mppt\",\"label"
    "\":\"MPPT, °C\",\"value\":true},{\"name\":\"mppt1_st\",\"label\":\"MPPT1 (2 заряд)\",\"value\":true}"
    ",{\"name\":\"mppt2_st\",\"label\":\"MPPT2 (2 заряд)\",\"value\":true},{\"name\":\"mppt_charging\",\""
    "label\":\"Солнце заряжает\",\"value\":false},{\"name\":\"charging\",\"label\":\"Заряд\",\"value\":fa"
    "lse},{\"name\":\"discharging\",\"label\":\"Разряд\",\"value\":false},{\"name\":\"load_on\",\"label\""
    ":\"Нагрузка вкл\",\"value\":false},{\"name\":\"dcac_dir\",\"label\":\"DC/AC (1 →DC, 2 →AC)\",\"value"
    "\":true},{\"name\":\"cfg_changed\",\"label\":\"Настройки изменены\",\"value\":false},{\"name\":\"wor"
    "k_mode\",\"label\":\"Режим (3 батарея, 5 сеть)\",\"value\":true},{\"name\":\"on_battery\",\"label\":"
    "\"От батареи\",\"value\":false},{\"name\":\"line_mode\",\"label\":\"От сети\",\"value\":false},{\"na"
    "me\":\"bypass\",\"label\":\"Байпас\",\"value\":false},{\"name\":\"mode_fault\",\"label\":\"Режим ава"
    "рия\",\"value\":false},{\"name\":\"fault\",\"label\":\"Код аварии\",\"value\":true},{\"name\":\"faul"
    "t_any\",\"label\":\"Авария\",\"value\":false},{\"name\":\"warning\",\"label\":\"Предупреждение\",\"v"
    "alue\":false},{\"name\":\"w_line_fail\",\"label\":\"Нет сети\",\"value\":false},{\"name\":\"w_out_sh"
    "ort\",\"label\":\"КЗ выхода\",\"value\":false},{\"name\":\"w_over_temp\",\"label\":\"Перегрев\",\"va"
    "lue\":false},{\"name\":\"w_fan\",\"label\":\"Вентилятор\",\"value\":false},{\"name\":\"w_bat_high\","
    "\"label\":\"Батарея высокая\",\"value\":false},{\"name\":\"w_bat_low\",\"label\":\"Батарея низкая\","
    "\"value\":false},{\"name\":\"w_bat_under\",\"label\":\"Батарея ниже отсечки\",\"value\":false},{\"na"
    "me\":\"w_overload\",\"label\":\"Перегрузка\",\"value\":false},{\"name\":\"w_eeprom\",\"label\":\"EEP"
    "ROM\",\"value\":false},{\"name\":\"w_power_limit\",\"label\":\"Ограничение мощности\",\"value\":fals"
    "e},{\"name\":\"w_pv1_high\",\"label\":\"PV1 высокое\",\"value\":false},{\"name\":\"w_pv2_high\",\"la"
    "bel\":\"PV2 высокое\",\"value\":false},{\"name\":\"w_mppt1_over\",\"label\":\"MPPT1 перегрузка\",\"v"
    "alue\":false},{\"name\":\"w_mppt2_over\",\"label\":\"MPPT2 перегрузка\",\"value\":false},{\"name\":\""
    "w_scc1_bat_low\",\"label\":\"SCC1 батарея\",\"value\":false},{\"name\":\"w_scc2_bat_low\",\"label\":"
    "\"SCC2 батарея\",\"value\":false},{\"name\":\"grid_tie\",\"label\":\"Hybrid\",\"value\":false},{\"na"
    "me\":\"set_out_prio\",\"label\":\"Приоритет выхода\",\"value\":true},{\"name\":\"set_chg_prio\",\"la"
    "bel\":\"Приоритет заряда\",\"value\":true},{\"name\":\"set_solar_prio\",\"label\":\"Приоритет солнца"
    "\",\"value\":true},{\"name\":\"set_ac_chg_a\",\"label\":\"Заряд от сети, А\",\"value\":true},{\"name"
    "\":\"set_max_chg_a\",\"label\":\"Заряд макс, А\",\"value\":true},{\"name\":\"set_bulk_v\",\"label\":"
    "\"Заряд C.V., В\",\"value\":true},{\"name\":\"set_float_v\",\"label\":\"Заряд float, В\",\"value\":t"
    "rue},{\"name\":\"set_recharge_v\",\"label\":\"Сеть ниже, В\",\"value\":true},{\"name\":\"set_redisch"
    "_v\",\"label\":\"Батарея выше, В\",\"value\":true},{\"name\":\"set_cutoff_v\",\"label\":\"Отсечка, В"
    "\",\"value\":true},{\"name\":\"set_bat_type\",\"label\":\"Тип батареи\",\"value\":true},{\"name\":\""
    "set_in_range\",\"label\":\"Вход UPS\",\"value\":true},{\"name\":\"set_out_model\",\"label\":\"Выход "
    "(0 single)\",\"value\":true},{\"name\":\"rated_va\",\"label\":\"Номинал, ВА\",\"value\":true},{\"nam"
    "e\":\"rated_w\",\"label\":\"Номинал, Вт\",\"value\":true},{\"name\":\"rated_bat_v\",\"label\":\"Бата"
    "рея ном, В\",\"value\":true},{\"name\":\"inv_fw\",\"label\":\"Прошивка\",\"value\":true},{\"name\":\""
    "energy_total\",\"label\":\"Всего, кВт·ч\",\"value\":true},{\"name\":\"pv_today\",\"label\":\"Солнце "
    "сегодня, кВт·ч\",\"value\":true},{\"name\":\"f_buzzer\",\"label\":\"Зуммер\",\"value\":false},{\"nam"
    "e\":\"f_ovl_bypass\",\"label\":\"Байпас перегрузки\",\"value\":false},{\"name\":\"f_lcd_escape\",\"l"
    "abel\":\"Экран 1 мин\",\"value\":false},{\"name\":\"f_ovl_restart\",\"label\":\"Рестарт перегрузки\""
    ",\"value\":false},{\"name\":\"f_temp_restart\",\"label\":\"Рестарт перегрева\",\"value\":false},{\"n"
    "ame\":\"f_backlight\",\"label\":\"Подсветка\",\"value\":false},{\"name\":\"f_src_alarm\",\"label\":\""
    "Сигнал нет сети\",\"value\":false},{\"name\":\"f_fault_record\",\"label\":\"Запись аварий\",\"value\""
    ":false},{\"name\":\"ac_chg_from\",\"label\":\"Заряд сети с\",\"value\":true},{\"name\":\"ac_chg_to\""
    ",\"label\":\"Заряд сети до\",\"value\":true},{\"name\":\"ac_load_from\",\"label\":\"Нагрузка сети с\""
    ",\"value\":true},{\"name\":\"ac_load_to\",\"label\":\"Нагрузка сети до\",\"value\":true}],\"actions\""
    ":[{\"name\":\"sim\",\"label\":\"Значения симулятора\"}]}]";

/* attachments, protocols, time, smart functions, links: drv_catalog.json (embedded) */
extern const char drv_catalog_start[] asm("_binary_drv_catalog_json_start");

/* The catalog stays in flash and goes to the app in slices ("mod_catalog"):
 * one ~60 KB reply does not fit in RAM on boards without PSRAM (C3 / C6), and
 * the app keeps it per firmware, so it is not resent after every edit.
 * The text is "[built-in...]" + "[drivers...]" joined into one array.
 * Built-in types have no "group": the app puts pump_guard / inverter under
 * "system", the rest under "logic". */
static size_t s_a, s_b;          /* built-in part without "]", driver part after "[" */
static const char *s_d;

static void parts(void)
{
    if (s_d || s_a) return;
    size_t a = strlen(CATALOG);
    while (a && CATALOG[a - 1] != ']') a--;
    const char *d = strchr(drv_catalog_start, '[');
    if (a && d) {
        s_a = a - 1;
        s_d = d + 1;
        s_b = strlen(s_d);
    } else {
        s_a = strlen(CATALOG);
    }
}

size_t mod_catalog_size(void)
{
    parts();
    return s_d ? s_a + 1 + s_b : s_a;
}

static char cat_at(size_t i)
{
    if (i < s_a) return CATALOG[i];
    if (i == s_a) return ',';
    return s_d[i - s_a - 1];
}

size_t mod_catalog_read(char *dst, size_t off, size_t n)
{
    size_t size = mod_catalog_size();
    if (off >= size) return 0;
    if (n > size - off) n = size - off;
    /* never split a UTF-8 letter: the slice goes out as a JSON string */
    while (n && off + n < size && ((uint8_t)cat_at(off + n) & 0xC0) == 0x80) n--;
    for (size_t k = 0; k < n; k++) dst[k] = cat_at(off + k);
    return n;
}
