# Adjustometer PCB

[English](README.md)

Płytka czujnika położenia pompy VP37, 45 × 36 mm, rewizja 1.4. Moduł Waveshare
RP2350-Zero albo RP2040-Zero steruje bezpośrednio cewkami czujnika w pompie i mierzy
ich stosunek; sam pomiar opisuje [instrukcja firmware](../../../src/Adjustometer/README.pl.md).
Obecny firmware nie działa na starszej płytce z oscylatorem.

## Przed podłączeniem

- Podaj stabilizowane 5 V. Wejście 12 V zasila tylko pomiar napięcia zasilania, który służy
  diagnostyce; pomiar położenia działa bez niego. Masa musi być wspólna.
- Odłącz zewnętrzne 5 V przed zasileniem modułu z USB: VBUS USB i pin 5 V modułu są połączone.
- Piny J1 1-5 to koniec A cewki, punkt wspólny cewek, koniec B, GND i temperatura paliwa;
  odpowiadają pinom wiązki pompy 1, 2, 3, 4 i 7. J2 1-5 to 5 V, GND, SDA, SCL i 12 V.
  Orientację sprawdź w instrukcji montażu.
- Wlutuj 47k jako R16 i R18. Firmware odwraca dzielnik 10k/47k na sterowanym końcu cewki
  stałą 57/47 z `hardwareConfig.h`; inne wartości rezystorów wymagają zgodnych stałych,
  inaczej moduł odrzuca każdy pomiar.
- Na C1-C5 użyj ceramiki C0G/NP0. Te filtry pracują blisko częstotliwości pobudzenia,
  a pojemność zmieniająca się z temperaturą płytki przesuwa odczyt położenia.
- Zbuduj firmware w montażu zgodnym z modułem: `rp2350-zero` albo `rp2040-zero`.
  Obecny firmware działał w tym układzie tylko z RP2350-Zero.

## Montaż i uruchomienie

[Szczegółowa instrukcja montażu (EN)](ASSEMBLY.md) zawiera schematy, podglądy, złącza, dobór
elementów i wymagania produkcyjne. Zachowuje nazwy i numerację z projektu KiCad.

Po sprawdzeniu sprzętu przejdź do [instrukcji firmware](../../../src/Adjustometer/README.pl.md).
Moduł jest gotowy kilka milisekund po włączeniu, w dowolnym położeniu nastawnika.
