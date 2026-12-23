# ECU PCB 3

[English](README.md)

To nowa dwuwarstwowa płytka ECU do obudowy Ford EEC-V. Firmware obsługuje jej magistrale I²C i nieodwracające drivery PWM; przed podłączeniem obciążenia sprawdź stan przy starcie i resecie.

## Przed podłączeniem

- Assembly `rp2350-plus` i `rp2040-plus` opisują magistrale PCB 3: Adjustometer na I²C0 (GP0/GP1) i ekspander PCF8574P pod `0x20` na I²C1 (GP2/GP3). GP4 odbiera wyjście modułu czujnika wzniosu iglicy G80 (U11, pin 78 złącza Ford); układ modułu nie jest jeszcze zaprojektowany, a firmware nie czyta jeszcze GP4.
- TC4427 nie odwraca sygnału: LOW wyłącza MOSFET. Assembly ustawiają `activeLow` false w węzłach `vp37` i `turbo`, więc firmware odwraca te piny PWM. Przed podłączeniem obciążenia sprawdź stan przy starcie i resecie.
- Pozostaje walidacja elektryczna i termiczna. Moduły CAN zachowują zasilanie 3,3 V, poza zakresem podanym dla TJA1050. Wymaga to sprawdzenia prototypu.
- Zasilanie, styki dzielące prąd i wymagane parametry elementów opisują mapa złącza i instrukcja montażu. Wymagana miedź zewnętrzna ma 70 µm; projekt ścieżek nie jest pomiarem dopuszczalnego prądu ciągłego.

## Montaż i uruchomienie

[Szczegółowa instrukcja montażu (EN)](ASSEMBLY.md) zawiera schematy, podglądy, złącza, dobór
elementów i wymagania produkcyjne. Zachowuje nazwy i numerację z projektu KiCad.

Po sprawdzeniu sprzętu przejdź do [instrukcji firmware](../../src/ECU/README.pl.md).
