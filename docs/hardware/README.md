# Hardware Design Files / Аппаратная документация

Common flat directory for the actual HoneyComb hardware design artifacts:
- PCB manufacturing Gerber package, including drill data as applicable.
- Electrical schematic (native project and/or readable export).
- Mechanical 3D models (native CAD and/or STEP/STL as applicable).

Use actual, identified hardware revisions and clear filenames. Keep associated files at this level; do not create subdirectories or duplicate language-specific graphics. Include only required design/manufacturing artifacts, not temporary exports or obsolete copies. Git preserves previous revisions.

Общая плоская папка для Gerber и сверловки PCB, принципиальной схемы и 3D-моделей. Указываем фактическую ревизию и понятные имена файлов; без вложенных папок, дубликатов, временных экспортов и архивов заменённых версий.

[PCB schematic](image.png) · [Gerber / drill package](Gerber_PCB_V_1.5.zip). The owner confirms the unchanged assembled platform is operational; the external HW-525 primary connection separates SYSTEM GND from PSU DC− despite both PCB netlist pins being named GND. See [power architecture](../en/02_Power_Supply_and_Management.md). CAD is not supplied here. / Владелец подтверждает работоспособность неизменённой платформы; фактическое внешнее подключение датчика описано в [главе питания](../ru/02_Power_Supply_and_Management.md). CAD в этой папке отсутствует.
