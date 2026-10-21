import machine
import ssd1306
import time

print("Настройка I2C, дисплея и тест ленты...")

# Настраиваем I2C для дисплея (SDA=11, SCL=12)
try:
    i2c = machine.I2C(0, scl=machine.Pin(12), sda=machine.Pin(11))
    print("I2C инициализирован на пинах SDA=11, SCL=12")
except Exception as e:
    print("Ошибка при настройке I2C:", str(e))

# Проверяем I2C устройства
try:
    devices = i2c.scan()
    if devices:
        print("Найдены I2C устройства с адресами:", [hex(device) for device in devices])
    else:
        print("I2C устройства не найдены! Проверь подключение дисплея.")
except Exception as e:
    print("Ошибка при сканировании I2C:", str(e))

# Настраиваем дисплей (128x64, адрес 0x3C)
try:
    display = ssd1306.SSD1306_I2C(128, 64, i2c, addr=0x3C)
    print("Дисплей SSD1306 128x64 инициализирован с адресом 0x3C")
except Exception as e:
    print("Ошибка инициализации дисплея с адресом 0x3C:", str(e))
    try:
        display = ssd1306.SSD1306_I2C(128, 64, i2c, addr=0x3D)
        print("Дисплей инициализирован с адресом 0x3D")
    except Exception as e:
        print("Ошибка инициализации дисплея с адресом 0x3D:", str(e))

# Пробуем "включить" ленту через один из пинов (39, 37, 35) как питание
try:
    print("Попытка настройки пина 39 как выход (тест питания)...")
    led_pin = machine.Pin(39, machine.Pin.OUT)
    print("Пин 39 настроен (хотя он input-only, это только для теста)")
except Exception as e:
    print("Ошибка настройки пина 39:", str(e))

print("Запуск бегущей строки и теста ленты...")

# Текст для дисплея
text = "Lev & Grok"
x_position = 128  # Начальная позиция текста (справа)

while True:
    try:
        # Очищаем дисплей
        display.fill(0)
        display.text(text, x_position, 0)
        display.show()
        print(f"Дисплей: текст '{text}' на позиции x={x_position}")

        # Пробуем "включить" ленту (тест питания)
        print("Попытка включить ленту через пин 39...")
        led_pin.value(1)
        print("Лента: пин 39 ВКЛ (проверь, светится ли лента белым)")

        time.sleep(1)

        # Очищаем дисплей
        display.fill(0)
        display.show()
        print("Дисплей ВЫКЛ")

        # Пробуем "выключить" ленту
        print("Попытка выключить ленту...")
        led_pin.value(0)
        print("Лента: пин 39 ВЫКЛ")

        # Сдвигаем текст влево
        x_position -= 4
        if x_position < -len(text) * 8:
            x_position = 128
            print("Текст вернулся в начальную позицию")

        time.sleep(1)
    except Exception as e:
        print("Ошибка при работе:", str(e))
        time.sleep(1)