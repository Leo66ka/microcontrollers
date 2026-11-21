/* Module catalog for the app's editor (generated from mod_catalog.py rules; edit here). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "mod.h"

static const char CATALOG[] =
    "[{\"type\":\"channel\",\"name\":\"Канал\",\"icon\":\"toggle_on\",\"desc\":\"Нагрузка с ручным управлением, таймером"
    " и расписанием; приоритет решает, что отключится при просадке напряжения. Выход «on» привяжите к сиг"
    "налу с пинами.\",\"params\":[{\"key\":\"priority\",\"label\":\"Приоритет\",\"kind\":\"enum\",\"default\":\"low\",\"optio"
    "ns\":[[\"low\",\"Низкий: отключается первым\"],[\"high\",\"Высокий: при сильной просадке\"],[\"absolute\",\"Абсо"
    "лютный: никогда\"]]},{\"key\":\"shed\",\"label\":\"Модуль отключения нагрузки\",\"kind\":\"module\",\"filter\":\"she"
    "dding\"},{\"key\":\"start\",\"label\":\"После включения питания\",\"kind\":\"enum\",\"default\":\"last\",\"options\":[["
    "\"last\",\"как было\"],[\"off\",\"выключен\"],[\"on\",\"включён\"]]},{\"key\":\"schedule.enabled\",\"label\":\"Расписан"
    "ие\",\"kind\":\"bool\",\"default\":false},{\"key\":\"schedule.on\",\"label\":\"Включать в\",\"kind\":\"time\",\"default\""
    ":\"08:00\"},{\"key\":\"schedule.off\",\"label\":\"Выключать в\",\"kind\":\"time\",\"default\":\"20:00\"}],\"outs\":[{\"na"
    "me\":\"on\",\"label\":\"Включён (с учётом отключения)\",\"value\":false},{\"name\":\"requested\",\"label\":\"Запроше"
    "н\",\"value\":false},{\"name\":\"manual\",\"label\":\"Ручное состояние\",\"value\":false},{\"name\":\"shed\",\"label\":"
    "\"Отключён по напряжению\",\"value\":false},{\"name\":\"timer_left_s\",\"label\":\"Таймер, с\",\"value\":true}],\"a"
    "ctions\":[{\"name\":\"on\",\"label\":\"Включить\"},{\"name\":\"off\",\"label\":\"Выключить\"},{\"name\":\"toggle\",\"label"
    "\":\"Переключить\"},{\"name\":\"timer\",\"label\":\"Таймер\",\"args\":[{\"key\":\"seconds\",\"label\":\"Секунд\",\"kind\":\""
    "int\",\"default\":1800}]}]},{\"type\":\"shedding\",\"name\":\"Отключение нагрузки\",\"icon\":\"battery_alert\",\"des"
    "c\":\"Следит за напряжением: ниже «низкого» порога отключает каналы с низким приоритетом, ниже «высоко"
    "го» — и с высоким. Возврат выше порога + гистерезис.\",\"params\":[{\"key\":\"source\",\"label\":\"Напряжение "
    "(сигнал-число)\",\"kind\":\"signal\",\"filter\":\"value\"},{\"key\":\"low\",\"label\":\"Низкий порог\",\"kind\":\"float\""
    ",\"unit\":\"В\",\"default\":12.0,\"help\":\"0 = выкл\"},{\"key\":\"high\",\"label\":\"Высокий порог (ниже низкого)\",\""
    "kind\":\"float\",\"unit\":\"В\",\"default\":11.5,\"help\":\"0 = выкл\"},{\"key\":\"hyst\",\"label\":\"Гистерезис\",\"kind\""
    ":\"float\",\"unit\":\"В\",\"default\":0.5},{\"key\":\"delay_ms\",\"label\":\"Задержка\",\"kind\":\"int\",\"unit\":\"мс\",\"de"
    "fault\":10000}],\"outs\":[{\"name\":\"level\",\"label\":\"Уровень 0/1/2\",\"value\":true},{\"name\":\"low\",\"label\":\""
    "Отключены низкие\",\"value\":false},{\"name\":\"high\",\"label\":\"Отключены высокие\",\"value\":false},{\"name\":\""
    "value\",\"label\":\"Напряжение\",\"value\":true}],\"actions\":[]},{\"type\":\"button\",\"name\":\"Кнопка → действие\""
    ",\"icon\":\"touch_app\",\"desc\":\"При нажатии (сигнал вкл/выкл переходит в «вкл») выполняет действие над к"
    "аналом или ручным сигналом.\",\"params\":[{\"key\":\"input\",\"label\":\"Кнопка (сигнал)\",\"kind\":\"signal\",\"fil"
    "ter\":\"bool\"},{\"key\":\"action\",\"label\":\"Действие\",\"kind\":\"enum\",\"default\":\"toggle\",\"options\":[[\"toggle"
    "\",\"переключить\"],[\"on\",\"включить\"],[\"off\",\"выключить\"],[\"timer\",\"таймер канала\"],[\"all_off\",\"выключи"
    "ть все каналы\"]]},{\"key\":\"target\",\"label\":\"Что\",\"kind\":\"target\"},{\"key\":\"minutes\",\"label\":\"Минут для"
    " таймера\",\"kind\":\"float\",\"default\":30}],\"outs\":[{\"name\":\"pressed\",\"label\":\"Нажата\",\"value\":false},{\""
    "name\":\"presses\",\"label\":\"Нажатий\",\"value\":true}],\"actions\":[{\"name\":\"press\",\"label\":\"Нажать\"}]},{\"ty"
    "pe\":\"logic\",\"name\":\"Логика\",\"icon\":\"account_tree\",\"desc\":\"Объединяет сигналы: И, ИЛИ, исключающее ИЛ"
    "И, НЕ.\",\"params\":[{\"key\":\"op\",\"label\":\"Операция\",\"kind\":\"enum\",\"default\":\"and\",\"options\":[[\"and\",\"И "
    "(все вкл)\"],[\"or\",\"ИЛИ (любой вкл)\"],[\"xor\",\"исключающее ИЛИ\"],[\"nand\",\"И-НЕ\"],[\"nor\",\"ИЛИ-НЕ\"],[\"no"
    "t\",\"НЕ (все выкл)\"]]},{\"key\":\"inputs\",\"label\":\"Входы\",\"kind\":\"signals\",\"filter\":\"bool\"}],\"outs\":[{\"n"
    "ame\":\"out\",\"label\":\"Результат\",\"value\":false}],\"actions\":[]},{\"type\":\"delay\",\"name\":\"Задержка\",\"icon"
    "\":\"timer\",\"desc\":\"Повторяет входной сигнал с задержкой включения и/или выключения (антидребезг, «вык"
    "лючить через 5 минут после…»).\",\"params\":[{\"key\":\"input\",\"label\":\"Вход\",\"kind\":\"signal\",\"filter\":\"bo"
    "ol\"},{\"key\":\"on_ms\",\"label\":\"Задержка включения\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":0},{\"key\":\"off_m"
    "s\",\"label\":\"Задержка выключения\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":0}],\"outs\":[{\"name\":\"out\",\"label"
    "\":\"Выход\",\"value\":false}],\"actions\":[]},{\"type\":\"pump_guard\",\"name\":\"Защита насоса (ULP)\",\"icon\":\"wa"
    "ter_drop\",\"desc\":\"Защита от сухого хода в сопроцессоре ULP: работает даже при перезагрузке и обновле"
    "нии. Питание → насос вкл; нет давления дольше проверки → выкл; пауза → снова пуск (0 = ждать кнопку)"
    ". Пины — только RTC (GPIO1–18, 21) и не заняты другими.\",\"params\":[{\"key\":\"pump\",\"label\":\"Выход насо"
    "са / реле\",\"kind\":\"gpio\",\"role\":\"ulp\"},{\"key\":\"pressure\",\"label\":\"Вход давления\",\"kind\":\"gpio\",\"role"
    "\":\"ulp\",\"help\":\"0 = нет\"},{\"key\":\"button\",\"label\":\"Кнопка пуска\",\"kind\":\"gpio\",\"role\":\"ulp\",\"help\":\""
    "0 = нет\"},{\"key\":\"state\",\"label\":\"Вход состояния\",\"kind\":\"gpio\",\"role\":\"ulp\",\"help\":\"0 = нет\"},{\"key"
    "\":\"pressure_active_high\",\"label\":\"Давление есть при 1\",\"kind\":\"bool\",\"default\":false},{\"key\":\"button"
    "_active_high\",\"label\":\"Кнопка нажата при 1\",\"kind\":\"bool\",\"default\":false},{\"key\":\"state_active_high"
    "\",\"label\":\"Состояние активно при 1\",\"kind\":\"bool\",\"default\":false},{\"key\":\"pump_active_low\",\"label\":"
    "\"Насос включается нулём\",\"kind\":\"bool\",\"default\":false},{\"key\":\"pull.pressure\",\"label\":\"Подтяжка дав"
    "ления\",\"kind\":\"enum\",\"default\":\"up\",\"options\":[[\"up\",\"к +3,3 В\"],[\"down\",\"к GND\"],[\"none\",\"без подтя"
    "жки\"]]},{\"key\":\"pull.button\",\"label\":\"Подтяжка кнопки\",\"kind\":\"enum\",\"default\":\"up\",\"options\":[[\"up\""
    ",\"к +3,3 В\"],[\"down\",\"к GND\"],[\"none\",\"без подтяжки\"]]},{\"key\":\"pull.state\",\"label\":\"Подтяжка состоя"
    "ния\",\"kind\":\"enum\",\"default\":\"up\",\"options\":[[\"up\",\"к +3,3 В\"],[\"down\",\"к GND\"],[\"none\",\"без подтяжк"
    "и\"]]},{\"key\":\"mode\",\"label\":\"Режим\",\"kind\":\"enum\",\"default\":\"auto\",\"options\":[[\"auto\",\"Авто\"],[\"off\""
    ",\"Выкл (пуск запрещён)\"]]},{\"key\":\"check_s\",\"label\":\"Нет давления дольше → выкл\",\"kind\":\"int\",\"unit\""
    ":\"с\",\"default\":60},{\"key\":\"pause_s\",\"label\":\"Пауза перед повторным пуском\",\"kind\":\"int\",\"unit\":\"с\",\""
    "default\":1800,\"help\":\"0 = ждать кнопку\"},{\"key\":\"max_run_s\",\"label\":\"Максимум работы\",\"kind\":\"int\",\""
    "unit\":\"с\",\"default\":0,\"help\":\"0 = без ограничения\"},{\"key\":\"debounce_ms\",\"label\":\"Антидребезг входов"
    "\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":300},{\"key\":\"level.signal\",\"label\":\"Низкий уровень: сигнал-числ"
    "о\",\"kind\":\"signal\",\"filter\":\"value\"},{\"key\":\"level.min\",\"label\":\"Ниже этого → выкл\",\"kind\":\"float\",\""
    "default\":0,\"help\":\"0 = выкл; пока ниже, пауза не истекает (насос ждёт уровень, потом всю паузу)\"},{\"key\":\"level.delay_s\",\"label\":\"…дольше\",\"kind\":\"float\",\"unit\":\"с\",\"de"
    "fault\":5}],\"outs\":[{\"name\":\"on\",\"label\":\"Насос включён\",\"value\":false},{\"name\":\"pressure\",\"label\":\"Д"
    "авление есть\",\"value\":false},{\"name\":\"button\",\"label\":\"Кнопка нажата\",\"value\":false},{\"name\":\"state\""
    ",\"label\":\"Вход состояния\",\"value\":false},{\"name\":\"running\",\"label\":\"Работает\",\"value\":false},{\"name\""
    ":\"stopped\",\"label\":\"Остановлен\",\"value\":false},{\"name\":\"mode_auto\",\"label\":\"Режим авто\",\"value\":fals"
    "e},{\"name\":\"alive\",\"label\":\"ULP работает\",\"value\":false},{\"name\":\"low_level\",\"label\":\"Низкий уровень"
    "\",\"value\":false},{\"name\":\"shutdown_in_s\",\"label\":\"До отключения, с\",\"value\":true},{\"name\":\"pause_lef"
    "t_s\",\"label\":\"До повторного пуска, с\",\"value\":true},{\"name\":\"phase_s\",\"label\":\"В текущей фазе, с\",\"v"
    "alue\":true},{\"name\":\"starts\",\"label\":\"Пусков\",\"value\":true},{\"name\":\"dry_count\",\"label\":\"Отключений "
    "без давления\",\"value\":true},{\"name\":\"low_count\",\"label\":\"Отключений по уровню\",\"value\":true},{\"name\""
    ":\"total_on_h\",\"label\":\"Наработка, ч\",\"value\":true}],\"actions\":[{\"name\":\"start\",\"label\":\"Пуск\"},{\"nam"
    "e\":\"stop\",\"label\":\"Стоп\"},{\"name\":\"auto\",\"label\":\"Авто\"},{\"name\":\"off\",\"label\":\"Выкл\"}]},{\"type\":\"in"
    "verter\",\"name\":\"Инвертор PI18\",\"icon\":\"solar_power\",\"desc\":\"Гибридный инвертор (Easun / MPP Solar / "
    "Voltronic) по COM-порту через преобразователь RS232, или встроенный симулятор.\",\"params\":[{\"key\":\"mo"
    "de\",\"label\":\"Режим\",\"kind\":\"enum\",\"default\":\"sim\",\"options\":[[\"sim\",\"Симулятор\"],[\"uart\",\"COM-порт\"]"
    ",[\"off\",\"Выкл\"]]},{\"key\":\"uart\",\"label\":\"COM-порт (пин UART)\",\"kind\":\"uart\"},{\"key\":\"poll\",\"label\":\""
    "Опрашивать (выкл = только слушать)\",\"kind\":\"bool\",\"default\":true},{\"key\":\"interval_ms\",\"label\":\"Пери"
    "од опроса\",\"kind\":\"int\",\"unit\":\"мс\",\"default\":5000},{\"key\":\"check_crc\",\"label\":\"Проверять CRC\",\"kind"
    "\":\"bool\",\"default\":true},{\"key\":\"feed_grid\",\"label\":\"Гибрид: излишки в сеть\",\"kind\":\"bool\",\"default\""
    ":true},{\"key\":\"rated_va\",\"label\":\"Мощность инвертора\",\"kind\":\"int\",\"unit\":\"ВА\",\"default\":5000}],\"out"
    "s\":[{\"name\":\"frames\",\"label\":\"Декодировано пакетов\",\"value\":true},{\"name\":\"grid_ok\",\"label\":\"Сеть подключена\",\"v"
    "alue\":false},{\"name\":\"export\",\"label\":\"Отдаёт в сеть\",\"value\":false},{\"name\":\"import\",\"label\":\"Берёт"
    " из сети\",\"value\":false},{\"name\":\"pv_w\",\"label\":\"Солнце, Вт\",\"value\":true},{\"name\":\"pv_v\",\"label\":\"П"
    "анели, В\",\"value\":true},{\"name\":\"grid_v\",\"label\":\"Сеть, В\",\"value\":true},{\"name\":\"grid_hz\",\"label\":\""
    "Сеть, Гц\",\"value\":true},{\"name\":\"out_w\",\"label\":\"Нагрузка, Вт\",\"value\":true},{\"name\":\"out_va\",\"label"
    "\":\"Нагрузка, ВА\",\"value\":true},{\"name\":\"out_v\",\"label\":\"Выход, В\",\"value\":true},{\"name\":\"out_hz\",\"la"
    "bel\":\"Выход, Гц\",\"value\":true},{\"name\":\"load_pct\",\"label\":\"Загрузка, %\",\"value\":true},{\"name\":\"bat_v"
    "\",\"label\":\"Батарея, В\",\"value\":true},{\"name\":\"bat_chg_a\",\"label\":\"Заряд, А\",\"value\":true},{\"name\":\"b"
    "at_dis_a\",\"label\":\"Разряд, А\",\"value\":true},{\"name\":\"bat_cap\",\"label\":\"Батарея, %\",\"value\":true},{\"n"
    "ame\":\"temp\",\"label\":\"Температура, °C\",\"value\":true}],\"actions\":[{\"name\":\"sim\",\"label\":\"Значения симу"
    "лятора\"}]}]";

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
