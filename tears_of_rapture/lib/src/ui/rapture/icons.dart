import 'package:flutter/material.dart';

/// Icons a user can give to signals, cards and menus (stored by name in presets).
const iconCatalog = <String, IconData>{
  'lightbulb': Icons.lightbulb,
  'water_drop': Icons.water_drop,
  'water': Icons.water,
  'bolt': Icons.bolt,
  'power': Icons.power,
  'power_settings_new': Icons.power_settings_new,
  'battery_full': Icons.battery_full,
  'battery_alert': Icons.battery_alert,
  'battery_charging_full': Icons.battery_charging_full,
  'solar_power': Icons.solar_power,
  'wb_sunny': Icons.wb_sunny,
  'electrical_services': Icons.electrical_services,
  'thermostat': Icons.thermostat,
  'device_thermostat': Icons.device_thermostat,
  'ac_unit': Icons.ac_unit,
  'local_fire_department': Icons.local_fire_department,
  'heat_pump': Icons.heat_pump,
  'air': Icons.air,
  'mode_fan_off': Icons.mode_fan_off,
  'speed': Icons.speed,
  'compress': Icons.compress,
  'opacity': Icons.opacity,
  'shower': Icons.shower,
  'pool': Icons.pool,
  'grass': Icons.grass,
  'yard': Icons.yard,
  'garage': Icons.garage,
  'door_front': Icons.door_front_door,
  'lock': Icons.lock,
  'sensor_door': Icons.sensors,
  'motion': Icons.directions_run,
  'notifications': Icons.notifications,
  'warning': Icons.warning_amber,
  'error': Icons.error_outline,
  'check_circle': Icons.check_circle_outline,
  'toggle_on': Icons.toggle_on,
  'radio_button': Icons.radio_button_checked,
  'touch_app': Icons.touch_app,
  'timer': Icons.timer,
  'schedule': Icons.schedule,
  'palette': Icons.palette,
  'grid_on': Icons.grid_on,
  'tv': Icons.tv,
  'light': Icons.light,
  'highlight': Icons.highlight,
  'memory': Icons.memory,
  'router': Icons.router,
  'wifi': Icons.wifi,
  'home': Icons.home,
  'cottage': Icons.cottage,
  'factory': Icons.factory,
  'settings': Icons.settings,
  'tune': Icons.tune,
  'star': Icons.star,
  'favorite': Icons.favorite,
  'pets': Icons.pets,
  'music_note': Icons.music_note,
  'circle': Icons.circle,
};

IconData iconFor(String name, {IconData fallback = Icons.circle_outlined}) =>
    iconCatalog[name] ?? fallback;

/// Grid of icons; returns the chosen name ('' = no icon).
Future<String?> pickIcon(BuildContext context, String current) =>
    showDialog<String>(
      context: context,
      builder: (ctx) => AlertDialog(
        title: const Text('Иконка'),
        content: SizedBox(
          width: 420,
          child: GridView.count(
            shrinkWrap: true,
            crossAxisCount: 7,
            children: [
              for (final e in iconCatalog.entries)
                IconButton(
                  tooltip: e.key,
                  isSelected: e.key == current,
                  style: IconButton.styleFrom(
                    backgroundColor: e.key == current
                        ? Theme.of(ctx).colorScheme.primaryContainer
                        : null,
                  ),
                  icon: Icon(e.value),
                  onPressed: () => Navigator.pop(ctx, e.key),
                ),
            ],
          ),
        ),
        actions: [
          TextButton(
            onPressed: () => Navigator.pop(ctx, ''),
            child: const Text('Без иконки'),
          ),
          TextButton(
            onPressed: () => Navigator.pop(ctx),
            child: const Text('Отмена'),
          ),
        ],
      ),
    );
