# Jak ECU steruje nastawnikiem VP37

[English](CONTROL.md) · [Uruchomienie ECU](../README.pl.md)

Regulator ustawia położenie nastawnika pompy. Żądanie kierowcy przechodzi przez rampę, a
regulator porównuje jej wynik z pomiarem Adjustometera. Mapa podtrzymania podaje wstępne
wysterowanie; człony P, I i D korygują błąd. Korekcja prądu, napięcia i rezystancji
dostosowuje wynik do warunków elektrycznych.

## Jak czytać wielkości

| Wielkość | Znaczenie |
| --- | --- |
| Żądane położenie, % | Udział użytecznego skoku. Domyślnie 100% żądania odpowiada 90% skalibrowanego skoku; granicę zmienia limit skoku fizycznego (`X13`). Nie jest to pomiar dawki paliwa w mg/skok. |
| Położenie fizyczne, % | Udział pełnego skoku między skalibrowanym minimum a maksimum. Mapy i reguły górnego zakresu używają tej skali. |
| Położenie i uchyb, jednostki skoku | Jednostka regulatora i wszystkich nastaw położenia: 0 w skalibrowanym spoczynku, 8192 (`VP37_STROKE_UNITS`) w skalibrowanej górze. Kod firmware odczytuje i zadaje ją również przez `VP37_readPositionNormalized()` i `VP37_setPositionDemandNormalized()`; żądanie podlega limitowi skoku fizycznego. Nastawy, których nazwa kończy się jeszcze na `_HZ`, też są w tej jednostce. |
| Skala czujnika | To, co podaje Adjustometer: jego baseline minus wartość filtrowana. Rośnie, gdy nastawnik się podnosi, i może być ujemna. Kalibracja mierzy na niej oba końce, a ECU przelicza każdy odczyt na jednostki skoku. |
| PWM, Hz | Częstotliwość przełączania stopnia mocy: 200 Hz. |
| PWM, counts | Wysterowanie w jednostkach regulatora; nie należy czytać go bezpośrednio jako procentu wypełnienia. |
| P / Kp | P to bieżący wkład proporcjonalny do wysterowania, Kp to jego wzmocnienie. Analogicznie I jest stanem korekcji, a Ki jej nastawą. |

Kolejne rozdziały opisują tor żądania, utrzymanie położenia i korekcje elektryczne.
[Instrukcja stanowiska](BENCH.pl.md) opisuje polecenia oraz zapis pomiaru;
[implementacja](IMPLEMENTATION.pl.md) opisuje rdzenie, synchronizację i pamięć.

## Zadawanie położenia i przygotowanie wejścia

`hal_status_t VP37_setPositionDemandPercentage(VP37Pump *pump, float percent)`
przyjmuje 0-100% użytecznego skoku.
`hal_status_t VP37_setPositionDemandValue(VP37Pump *pump, int32_t value)`
przyjmuje jednostki skoku w granicach
`VP37_getPositionDemandMinValue()` i `VP37_getPositionDemandMaxValue()`.
Użyteczny skok kończy się przy `VP37_PHYSICAL_LIMIT_PERCENT`
skalibrowanego zakresu. Ograniczenie utrzymuje nastawnik poniżej obszarów
ujemnej sztywności u góry, kosztem największych dawek. Wartość 100 przywraca
pełny skok. Limit jest udziałem skoku: powyżej zera i najwyżej 100; pilnuje
tego kompilacja i tak samo komenda stanowiska `X13`.

Martwa strefa całkowania rośnie silnie powyżej 82% skoku, więc postój przy
pełnym żądaniu ustala się poniżej limitu. Oba API zapisują to samo
żądanie: wejście kierowcy, sterowanie silnikiem i testy używają jednej rampy,
feedforward i PID. Różnią się tylko jednostką. Nie ma osobnego trybu źródła,
flagi filtra ani alternatywnej ścieżki położenia. Awaryjny stop i kalibracja
pozostają osobnymi operacjami.

`sensors.c` przygotowuje wejście analogowe co 10 ms: zachowuje ułamkowe
procenty, stosuje filtr 30 ms i martwą strefę 0,1 punktu procentowego,
a wynik udostępnia przez `getDriverDemandPercent()`. Zero trafia do wyniku
bez opóźnienia filtra. Odczytują go bezpośrednie żądanie kierowcy
oraz `engineOperation`; aplikacja wybiera żądanie przekazane VP37.
Opcjonalne sterowanie silnikiem włącza `ECU_ENGINE_CONTROL_ENABLED` w `config.h`.

## Skalibrowany skok i temperatura paliwa

VP37 czyta szybką ramkę Adjustometera na skali czujnika, jako baseline minus
wartość filtrowaną, i od razu przelicza ją na jednostki skoku: skalibrowany
spoczynek daje 0, skalibrowana góra 8192. Odczyty poza końcami zachowują
proporcjonalną odległość. Wszystko po odczycie, od rampy po telemetrię,
pracuje w jednostkach skoku, więc inna skala czujnika nie zmienia niczego
powyżej przeliczenia. Kalibracja, zapisana referencja i kontrola przy starcie
pracują na skali czujnika, bo to one wyznaczają skok. Adjustometer publikuje
też `PULSE`, wartość bezwzględną odchylenia; regulacja z niego nie korzysta.
Odczyt z utratą sygnału albo z niegotowym baseline zostawia poprzednie
położenie, a każdy z tych statusów zatrzymuje regulator.

Regulacja staje też wtedy, gdy przez 20 ms nie przyjęła żadnej ramki
(`VP37_ADJ_COMM_CUTOFF_MS`). Czas biegnie od ostatniej przyjętej ramki,
a każdy krok porównuje go z chwilą swojej następnej decyzji: początek
następnego kroku plus czas od początku kroku do końca jego odczytu. Krok, którego następna decyzja
wypadłaby po odcięciu, wyłącza napęd od razu. Wolne nieudane odczyty kończą
więc napęd w ciągu 20 ms, o ile żaden nie trwa dłużej od poprzedniego.
Nieudany odczyt jest ponawiany w tym samym kroku tylko wtedy, gdy kolejny
transfer, razem z odtwarzaniem magistrali w HAL, zdąży przed odcięciem.

### Start z zapisaną kalibracją

ECU i VP37TestBench korzystają ze wspólnej procedury startowej. VP37 mierzy
stabilne MIN przy zerowym poleceniu dawki i porównuje wynik z zapisem we
flashu. MIN w odległości do 147 jednostek od zapisanego spoczynku
(`VP37_REFERENCE_REST_TOLERANCE_HZ`) przyjmuje referencję: zapisana szerokość
skoku zaczyna się w świeżym MIN, a MIDDLE jest wyliczanym środkiem skoku.
Nastawnik się nie rusza. Pasmo obejmuje dryf spoczynku zmierzony na
stanowisku przy grzaniu i stygnięciu pompy, 0,74 jednostki na °C, w całym
zakresie temperatury paliwa od -40 do 120 °C, oraz 28 jednostek rozrzutu
w jednej temperaturze. Referencja
zapisana przy gorącej pompie działa więc także przy zimnym starcie.
Temperatura paliwa nie bierze udziału w tym sprawdzeniu, więc awaria
czujnika temperatury niczego tu nie zmienia.

Start bez użytecznego zapisu uruchamia do trzech pełnych przejazdów. Każdy
mierzy MIN, MAX przy 80% PWM i sprawdza powrót do stabilnego spoczynku. Dwie
próby zgodne do 40 jednostek pod względem położenia MIN i szerokości skoku
wyznaczają nową referencję. Po udanym zapisie ECU używa jej przy następnym
starcie. Przy błędzie zapisu zakwalifikowana oś pozostaje dostępna w bieżącej
sesji.

Zapisaną referencję zastępuje tylko polecenie: wymuszona kalibracja albo
`calclear` przed następnym startem. MIN dalej od niej niż próg jest usterką.
Przejazd się nie odbywa, a pompa pozostaje zatrzymana do wymuszonej
kalibracji albo następnego startu.

W ECU wyjście P7 ekspandera PCF8574 steruje tranzystorem Q10 i przekaźnikiem
K1, który zasila zawór odcinający paliwo w pompie. Przed kalibracją ECU
ustawia P7 w stan niski. Sprawdza pin przed każdym przejazdem, przy każdej
próbce z aktywnym poleceniem 80% PWM oraz przed zapisem referencji. Stan
wysoki lub błąd odczytu I²C przerywa przejazd. Odczyt dotyczy pinu
ekspandera. Styki przekaźnika i zawór nie mają własnego sprzężenia zwrotnego.

Podczas przejazdu z odciętym paliwem wał może się obracać od rozrusznika
lub podczas holowania. Jeśli wał wciąż się obraca, gdy dwa przejazdy dadzą
zgodny wynik, ECU wyznacza oś w RAM i zachowuje dotychczasową zawartość
flash. Przy automatycznym starcie ECU może otworzyć zawór, gdy wał obraca
się z prędkością do 5000 obr./min i działa przerwanie Halla.
Błąd rejestracji przerwania powoduje U190C i pozostawia pompę zatrzymaną.
Cztery kolejne okresy Halla powyżej limitu powodują P0219. Po ustawieniu P7 w stan wysoki ECU
ponownie sprawdza pin i limit obrotów. Jeśli sprawdzenie się nie powiedzie,
ECU wyłącza P7, zeruje polecenie dawki i zgłasza przerwany start.

VP37TestBench ma własną regułę: start ani nie przełącza zaworu stop, ani go
nie odczytuje, więc kalibracja działa niezależnie od stanu zaworu. Pompa,
która wystartowała, dostaje otwarty zawór bez sprawdzania odczytu.

Jeśli Adjustometer nie poda baseline w wyznaczonym czasie, watchdog
restartuje ECU. Do udanej kalibracji zawór stop pozostaje zamknięty, a wejście
RPM działa. ECU może powtórzyć nieudaną lub przerwaną próbę najwyżej dwa
razy (`ECU_VP37_START_RETRIES`). Między próbami musi upłynąć co najmniej
sekunda (`ECU_VP37_START_RETRY_MS`).
Każda próba zajmuje rdzeń obsługujący konsolę i konfigurator na około 1,5 s,
a gdy przejazdy trafią na limity czasu, nawet na około 12 s. Po ostatniej
pompa stoi do następnego startu albo wymuszonej kalibracji. Próba zakończona
przy zasilaniu ECU poza zakresem opisanym niżej się nie liczy: następna czeka
na powrót zasilania i rusza sekundę po nim. ECU uruchomione z samego USB
kalibruje się więc, gdy pojawi się szyna 12 V. Polecenie `X` w konsoli
stanowiska kończy wcześniej powtórki i to oczekiwanie. Sterowanie dawką rusza
po udanej kalibracji.

Zasilanie decyduje, czy próbka przejazdu się liczy i czy wyznaczona oś
przechodzi do sterowania. W obu miejscach rozstrzyga dzielnik ECU, ten sam
odczyt, który skaluje polecenie: od 8 V do 17 V, bez tej górnej wartości.
Ładowana szyna powyżej zakresu 15 V Adjustometera nie blokuje więc startu.
Bez odczytu ECU kalibracja nie rusza; flaga napięcia Adjustometera nie ma
na to wpływu.

ECU czyta Adjustometer także wtedy, gdy nic nie steruje pompą: między
próbami oraz po zatrzymaniu pompy lub nieudanym starcie. Odczytuje jedną
ramkę co 20 ms (`VP37_ADJ_MONITOR_PERIOD_MS`) i bierze z niej temperaturę
paliwa, nawet gdy sterowanie odrzuciłoby taką ramkę. Dopóki magistrala
działa, dioda Adjustometera nie zgłasza więc braku transakcji I2C.

Zakładka ECU w SerialConfiguratorze udostępnia dwa polecenia wymagające
uwierzytelnienia.

- `SC_VP37_CAL_RUN` pomija zapisaną referencję. Zaraz po przyjęciu
  polecenia ECU ustawia P7 w stan niski, odcinając paliwo pracującemu
  silnikowi. Rdzeń 1 zeruje PWM dawki, zanim przekaże pompę rdzeniowi 0
  do kalibracji. Jeśli przy końcowym sprawdzeniu wał wciąż się obraca,
  ECU pozostawia zawór zamknięty i zgłasza przerwaną próbę. Kolejną może
  rozpocząć, gdy minie 500 ms od ostatniego zbocza Halla i co najmniej
  sekunda od zakończenia poprzedniej próby. Udany zapis do flash zastępuje
  poprzednią referencję, nawet jeśli późniejsze sprawdzenie przerwie start.
- `SC_VP37_CAL_CLEAR` kasuje zapisaną referencję. Przy gotowej pompie
  wymaga zerowego żądania, nastawnika w spoczynku, zerowego PWM dawki,
  nieruchomego wału i zakończenia testów. Na granicy kroku rdzeń 1
  wstrzymuje sterowanie. Rdzeń 0 zamyka P7 i przed zapisem sprawdza, czy
  pin ma stan niski. ECU wznawia sterowanie na tej samej osi, jeśli może
  ponownie otworzyć zawór i potwierdzić stan wysoki P7. Bez potwierdzenia
  ponownego otwarcia pompa pozostaje zatrzymana. Jeśli ECU już na początku
  nie może bezpiecznie wstrzymać sterowania, zwraca `SC_NOT_READY BUSY`.

Odpowiedzi i pola stanu opisuje [protokół kalibracji](../../common/scDefinitions/PROTOCOL.pl.md#kalibracja-vp37).

Granice zostają tam, gdzie ustawiła je kalibracja. Adjustometer mierzy
stosunek cewek czujnika, a ten utrzymuje oba końce skoku niezależnie od
temperatury. Na stanowisku, przy pompie nagrzanej od 25 do 85 °C temperatury
paliwa, spoczynek przesunął się o 0,4 % skoku, a długość skoku zmieniła
się o 0,12 %, więc start z zapisaną referencją wchłania tę zmianę. Przy
szybkim grzaniu i stygnięciu temperatura paliwa nie nadążała za korpusem
pompy, więc korekta od niej i tak nie podążałaby za czujnikiem. Płytka
Adjustometera miała w tej próbie temperaturę pokojową, a poniżej 25 °C
nic nie mierzono.

## Regulacja położenia

### Nadążanie za zmianą żądania

Pierwsze żądanie po starcie rozpoczyna
rampę od skalibrowanego dołu, gdzie kalibracja pozostawia nastawnik.

VP37 używa PWM 200 Hz, wspólnego z filtrem okresu sterowania Adjustometera. Pojedynczy skok w górę od pierwszego cyklu jest
traktowany jako nieruchomy cel: rampa rośnie 225%/s ze wspomaganiem ruchu
0,6 i hamuje przed celem 750%/s². Nastawnik podąża za rampą i dojeżdża wolniej,
ograniczając przeregulowanie i oscylacje. Cel zmieniony ponownie w ciągu
25 ms jest śledzony do 300%/s bez hamowania. Wspomaganie w górę rośnie
z rampą do 250%/s, a dalej pozostaje stałe.

Zejście zachowuje 300%/s. Pojedynczy skok w dół ma pełne wspomaganie przez
25 ms, potem 0,3. Reguły górnego zakresu zależą od fizycznego położenia:
wspomaganie w górę maleje między 75% a 85%; od 75% zmieniają się zakres
całkowania i martwa strefa. Górne szybkości to 275%/s i 187,5%/s dla celu
nieruchomego. Tłumienie ustalonego celu jest opcjonalne (`H`, domyślnie
wyłączone). Jawnie ustawiona pochodna osiąga pełną wagę położenia między
85% a 90%, włącza się po ustaleniu celu i zanika przez 50 ms po wznowieniu ruchu.

Mapa podtrzymania i kompensacja napięcia/temperatury obowiązują w całym
zakresie. Po ustaleniu żądania dolna granica wspomagania wznoszenia podąża
za ujemną wyuczoną korektą całki; zejście poniżej celu zachowuje ograniczenie
potrzebne do postoju. Ruchome żądania zachowują pierwotną granicę.
Telemetria podaje `mode:position` i osobne `test:<name|none>`;
nie oznacza potencjometru jako osobnego trybu regulatora.

Wspomaganie w górę ma pełną wartość do 75% skalibrowanego skoku, liniowo
zanika do 85% i pozostaje wyłączone wyżej, ograniczając przyspieszenie
w wrażliwym obszarze. Mapa podtrzymania, wspomaganie w dół, rampa i API
zachowują swoje zadania.

### Postój w górnej części skoku

Przy stałym celu powyżej 85% skalibrowanego skoku poprawne sprzężenie oraz
aktywne kompensacje prądu i rezystancji pozwalają włączyć profil postoju.
Opóźnienie fazy przechwycenia maleje według istniejącego przejścia górnego
zakresu: od trzech sekund przy 85% do zera przy 90%. Wcześniej całkowanie,
strefa martwa i potwierdzanie blokady zachowują zwykłe reguły. W fazie
przechwycenia całkowanie zwalnia o połowę, strefa zwęża się do ±12 jednostek,
a potwierdzenie blokady ma najwyżej 5 ms i następuje w kroku regulatora.
Pomijane są wtedy starsza bramka średniego błędu i zwolnienie przez uchyb
średni. Duży utrzymujący się błąd nadal zwalnia blokadę.

Po trzech sekundach spełniania warunków ciągłe całkowanie ustaje,
a wzmocnienie proporcjonalne Kp zwiększa się w spokojnych oknach, nie częściej niż co
1,5 s, do trzykrotności ustawionego wzmocnienia przy 90% skoku. Dodatkowy
udział maleje do zera przy 85%. Jeden przyrost nie przekracza 0,01 PWM na jednostkę,
a równoczesne przesunięcie do I najwyżej 2,5 nominalnego counta PWM zachowuje
sterowanie. Dodatkowa górna pochodna maleje wraz ze wzrostem sztywności.
Ruchomy cel przywraca zwykłe P, także gdy limit całki nie pozwala w pełni
skompensować tej zmiany.

Jedna aktualizacja przy spokojnej pozycji albo przenosi zmianę wzmocnienia,
albo koryguje bias całki. Parowane przeniesienie zachowuje napęd; korekta
bias czeka na późniejszy przedział bez zmiany wzmocnienia.
Spokojna pozycja oznacza wariancję najwyżej 225 jednostek²
w aktualnym oknie od 0,3 do 0,6 s, z bieżącą próbką sprzężenia. Statystyka
odświeża się w każdym kroku regulacji. Aktualizacje następują nie częściej
niż co 1,5 s i używają 5% ustawionego Ki w całym zakresie postoju.
Krok korekty nie przekracza trzech
nominalnych countów PWM i wynika z uśrednionego błędu poza ±12 jednostek.
Ciągłe całkowanie pozostaje zablokowane; osobne kroki korekty usuwają ustalony
uchyb w granicach limitów całki i sterowania. Pola `uh`, `rkp`, `ierr`
oraz `I` pokazują spełnienie warunków profilu, efektywne wzmocnienie, wejście ciągłego
całkowania i zachowaną korektę. Profile badawcze zachowują własne reguły.

### Postój w dolnej i środkowej części skoku

Poza górnym profilem postoju 100 ms przy ustalonym celu w paśmie ±12 jednostek
zamraża całkę, aby nie zwiększać
siły przeciw tarciu statycznemu; w paśmie ±12 jednostek musi być też błąd uśredniony
z 0,3 s, więc przejście przez pasmo w trakcie dojazdu jej nie zamraża. Błąd
przekraczający ±40 jednostek rozpoczyna odliczanie 500 ms do zwolnienia całki. Powrót
do ±12 jednostek je kasuje; wahania wokół ±40 jednostek nie rozpoczynają go od nowa, więc
utrzymujący się dryf zwalnia całkę. Poniżej 75% skoku, gdzie strefa martwa
całki ma bazową szerokość, blokada wchodzi dopiero przy uśrednionym błędzie
w ±6 jednostek (nastawa `X8=<jednostki>`, 1-12), a uśredniony błąd poza ±12 jednostek przez 1 s ją
zwalnia (nastawa `X6=<ms>`, 0 wyłącza).

Gdy pozycja po raz pierwszy znajdzie się w ±40 jednostek od ustalonego celu poniżej
75% skoku, mnożnik termiczny nie spada poniżej wartości, z którą nastawnik
dojechał, do zmiany celu (nastawa `X7=0|1`). Dojazd w górę podnosi estymatę
rezystancji toru sterowania, a jej późniejsza relaksacja ściągałaby ustaloną
pozycję poniżej celu przy zamrożonej całce. Nagrzewanie cewki podnosi potem
estymatę i mnożnik idzie za tym wzrostem. Gdy mnożnik jest trzymany, cel pętli
prądu ma tę samą nadwyżkę ponad estymatę, więc pętla nie odbiera dodatkowego
napędu (nastawa `X9=0|1`). Przy zmianie celu mnożnik od razu wraca do
estymaty. Powyżej 75% skoku obie reguły są
wyłączone: tam prowadziły długie postoje do zrywów tarcia.

### Korekcja postoju zachowana przez spoczynek

Zwolnienie w spoczynku zeruje całkę, więc krok ze spoczynku musiałby
w trakcie dojazdu budować całą korekcję postoju od nowa. Na stanowisku PCB3
takie kroki uczyły się od nowa 60-85 countów PWM i dzwoniły 580-930 Hz RMS,
wobec 120-300 Hz w krokach, które zachowały całkę. Korekcja zwolnienia
przenosi część tej korekcji przez spoczynek.

Cel ustalony przez 1 s (`VP37_RELEASE_TRIM_SETTLE_S`) przy swobodnym
poleceniu zapisuje swój postój: położenie na skoku oraz potrzebną mu sumę
korekcji i całki. Swobodne oznacza, że wyjście nie jest obcięte, całka nie
stoi na limicie, a podłoga wznoszenia jej nie trzyma. Węzły zmieniają się
tylko wtedy, gdy napęd ich nie czyta: na końcu postoju, jeśli dojazd przekazał
już korekcję całce (opis niżej), a w przeciwnym razie przy następnym
zwolnieniu w spoczynku. Dwa węzły 11-węzłowej tablicy po obu stronach
zapisanego postoju przesuwają się wtedy o połowę różnicy między tą sumą
a korekcją w tym miejscu (`VP37_RELEASE_TRIM_LEARN_RATE`). Każdy postój
napędu uczy swoje węzły, nie tylko ostatni przed spoczynkiem, więc krok ze
spoczynku do poziomu, przez który napęd tylko przeszedł w drodze w górę,
także zaczyna z korekcją tego poziomu. Udział tarcia w jednym postoju uśrednia
się przez kolejne postoje, zamiast odwracać znak następnego dojazdu. Każdy węzeł mieści się w zakresie całki w swoim
położeniu i w stanowiskowym limicie całki, więc korekcja nigdy nie trzyma
więcej, niż mogłaby całka.

Po zwolnieniu feedforward dodaje korekcję interpolowaną w bieżącym położeniu,
co kształtuje dojazd ze spoczynku do stojącego celu. Dojazd kończy pierwszy
kwalifikujący się postój albo wcześniej cel, który przestaje stać: krok
w dół lub cel zmieniony ponownie w ciągu `VP37_TARGET_STABLE_MS`, jak przy
śledzonym żądaniu. Koniec dojazdu przekazuje korekcję całce w następnym
kroku: całka przejmuje korekcję z tego kroku, a feedforward spada o tyle
samo, więc polecenie zostaje tam, gdzie było. To, czego nie zmieszczą limity
całki, zostaje w feedforwardzie jako stała, a nasycona korekcja czeka na
swobodny krok. Do następnego spoczynku ruchy niosą wtedy całą korekcję
postoju tak jak całka. Zjazd zachowuje ją także poniżej węzłów, które ją
wyuczyły, gdzie korekcja interpolowana już by zniknęła, a śledzone żądanie
porusza się bez nachylenia korekcji między jej węzłami. Na stanowisku to
nachylenie, przeniesione dalej przez całkę, kosztowało wolny profil `cyclic`
10-21 % w `p95` i `max`.

Korekcja jest w RAM i zaczyna od zera przy każdym starcie VP37. Reset nastaw
`R` na stanowisku zachowuje wyuczone węzły, ale jak każdy reset korekcji
gubi to, co przejęła całka, więc korekcja znów podąża za położeniem. Uczona
korekcja mapy (`K1`) i oba profile badawcze mają własne prawa postoju, więc
tam korekcja zwolnienia ani się nie uczy, ani nie działa. Telemetria `mtrim`
podaje sumę obu korekcji użytych w kroku; po przekazaniu korekcja zwolnienia
pokazuje tylko część, której całka nie przejęła.

## Kompensacja napięcia i rezystancji

Temperatura paliwa jest pomiarem ze znakiem; prawidłowe zero i wartość ujemna
nie oznaczają awarii czujnika. Obecny model sterowania korzysta z poprawnych
odczytów powyżej 0 C i do 120 C. Poza tym zakresem lub przy błędzie czujnika
zachowuje ostatni mnożnik temperatury (po starcie równy 1) i niższy limit
dodatniej korekty PID. Tor zmierzonej rezystancji oraz ograniczenia mnożnika
pozostają bez zmian. Obsługa ujemnej temperatury w telemetrii nie potwierdza
działania zimnej pompy; to wymaga pomiarów na wychłodzonym układzie.


Kompensacja skaluje całe feedforward i PID przez `12 V / compensated voltage`. Bloki skanu
ADC docierają niezależnie od kroku regulacji pozycji. Rdzeń 1 odbiera je między krokami
położenia, także między obsługą turbo, RPM i testów poza osłoną terminu, oraz śledzi zbocza
bramki przez granice bloków. Każdy kod ADC jest kompensowany raz przy odbiorze (tablica
korekcji RP2040; kody RP2350 bez zmian). Krok 5 ms redukuje każdy zakończony impuls raz i
odświeża ostatnie okno napięcia w każdym kroku.

Średnia obejmuje ostatni okres PWM bez oczekiwania na zbocze prądu.
Gdy ma mniej niż 20 ms, ograniczona predykcja uwzględnia wiek środka okna
w chwili kroku i pół okresu PWM do zatrzaśnięcia wyjścia. Nachylenie napięcia
narasta przez filtr 20 ms, nie przekracza ostatniego zmierzonego nachylenia
i szybko maleje przy zwolnieniu lub odwróceniu rampy. Przesunięcie predykcji
jest ograniczone do ±0,5 V i zmienia tylko skalowanie polecenia. Odczyt
z samego kroku, używany bez świeżej średniej, ma filtr 50 ms bez predykcji. Pomiar prądu
oraz estymacja rezystancji używają osobnej średniej z tego samego okresu PWM co prąd.

Polecenie skaluje wyłącznie dzielnik ECU. Pomiar zasilania w Adjustometerze nie wchodzi do
żadnych obliczeń. Służy wyłącznie diagnostyce; o kalibracji startowej decyduje sam odczyt ECU.

Dzielnik ECU mierzy szynę stopnia mocy. Adjustometer mierzy tę samą szynę za diodą, która
zasila jego płytkę i stabilizator 5 V (D2 na płytce ECU, około 0,3 V), względem stabilizatora
3,3 V własnego modułu, więc jego odczyt różni się o spadek na diodzie i tolerancję tego
stabilizatora. Każdy krok sprawdza jeden odczyt drugim. Odczyt ECU poza normalnym zakresem
5-17 V jest zgłaszany, gdy Adjustometer podaje ważne 8-15 V, i dalej skaluje polecenie:
nasycony dzielnik pokazuje dolne ograniczenie szyny, więc może tylko zmniejszyć napęd. Bez
odczytu ECU polecenie przyjmuje 16,3 V, najwyższe oczekiwane zasilanie, więc brak odczytu nie
zwiększy napędu. Powyżej 17 V szyna jest za wysoka, gdy także Adjustometer pokazuje odczyt
ponad swoim zakresem; odczyt poniżej tego zakresu niczego nie potwierdza. Własna flaga napięcia
Adjustometera świadczy przeciw niemu tylko wtedy, gdy odczyt ECU leży w normalnej pracy,
8-16,3 V, i różni się od jego odczytu o więcej niż 1,5 V. Sprawny alternator przy słabym
akumulatorze trzyma szynę do 16,3 V, a Adjustometer flaguje taką szynę, gdy pokazuje więcej
niż 15 V. Błąd trwający 500 ms zgłasza P0560 (odczyt ECU), P0563 (szyna powyżej 17 V) albo
U190B (odczyt Adjustometera), a pierwszy krok bez błędu zdejmuje aktywny kod. Rdzeń 1, który
porównuje odczyty w każdym kroku, zapisuje początek każdego ciągu błędu, a ECU liczy 500 ms od
tej chwili. ECU widzi tylko część kroków, więc nie liczy ciągu sam: dwa krótkie błędy
rozdzielone czystym krokiem nigdy nie łączą się w jeden. Zatrzymana pompa niczego nie porównuje
i zostawia kody bez zmian. Kody tylko informują i nigdy nie zmieniają napędu.

### Wyznaczanie rezystancji cewki

Estymator rezystancji używa historycznego dopasowania do zatrzaśniętego PWM,
tak jak pętla prądowa. Każde polecenie zapisuje, czy położenie, podane PWM
i zasilanie pozostawały spokojne przez 150 ms po końcu rampy żądania.
Uczenie wymaga spełnienia tych warunków w chwili pomiaru oraz nadal spokojnego stanu bieżącego.
Opóźniona obserwacja z dojazdu nie staje się poprawna tylko dlatego, że dotarła później.

Pierwszą estymatę tworzą wyłącznie spokojne pomiary. Po uzyskaniu gotowości
również dopasowane pomiary podczas ruchu aktualizują ją z tą samą stałą 2 s.
Obserwowana rezystancja odzwierciedla opóźnienie prądu względem PWM podczas
przemiatania, więc estymata śledzi nagrzewanie cewki i pełni rolę feedforward
ruchu. Wolniejsza lub ograniczana aktualizacja zwiększała błąd cykliczny na stanowisku.

Okno spokoju dopuszcza zmianę położenia o 60 jednostek i PWM o 8 od wartości
odniesienia; przekroczenie ponawia okno. Każdy okres prądu aktualizuje powolną
estymatę najwyżej raz. Filtr używa odstępów obserwacji, ograniczonych do 50 ms
po przerwie. Łączna zmiana napięcia ponad 0,1 V wstrzymuje estymację na 100 ms.
Zdrowe nowe pomiary podtrzymują ostatnią gotową korektę podczas długich zmian
napięcia; ich utrata wygasza ją po 10 s. Zmiana zasilania jest wykrywana
z napięcia zmierzonego przed predykcją.

Telemetria pokazuje `vage` (wiek środka okna w µs), `vlead` (przesunięcie
predykcji w V przed dolną granicą 7 V), `vdot` (V/s), `rhold` (wstrzymanie
nauki przez zmianę zasilania lub napędu), `Robs` (ostatnia dopasowana
rezystancja w omach), `rmatch` (dopasowany pomiar), `rquiet` (kwalifikacja
historyczna), `rlearn` (aktualizacja w kroku) i `rlcnt` (licznik aktualizacji).
Niedopasowane obserwacje podtrzymują gotową estymatę bez zmiany jej wartości.
`scanus` mierzy odbiór i redukcję ADC, a `execus` cały krok sterowania;
oba w µs, bez oczekiwania na następny krok. `late` to największe spóźnienie
startu po terminie w ostatnim pełnym oknie 100 kroków, w µs, bez kroków
spóźnionych o cały okres; `ovr` liczy takie kroki od startu. Osłona rdzenia 1
ma pokrywać wartości `late` widziane na stanowisku.

## Sprzężenie prądowe

Ograniczona pętla proporcjonalna koryguje polecenie położenia przed mnożnikami
napięcia i temperatury. Celem jest nominalne feedforward plus PID położenia
wyrażone jako prąd fazy ON z pominięciem marginesów przy zboczach. Przeliczenie
zachowuje odniesienie estymatora rezystancji do surowego napięcia i kalibrację
dzielnika. Bocznik źródłowy nie mierzy recyrkulacji przy wyłączonym MOSFET,
więc cel nie oznacza średniego prądu cewki z całego okresu.

Zero bocznika zaczyna od mediany 256 odczytów przy starcie, zanim ruszy kod
sterowania. Ta mediana wypada na 8-12 pełnych kodach ADC, zależnie od tego,
co w tej chwili robią rdzenie, a każdy kod przesuwa przeregulowanie u góry
o około 20 Hz. Dlatego przy zwolnionym nastawniku skan dalej uczy zera:
50 ms po ostatnim zadaniu lub wyjściu PWM każde najnowsze okno jednego okresu,
w którym wszystkie próbki bocznika zostają poniżej progu wyłączenia bramki,
przesuwa je ze stałą czasową 1 s, z zachowaniem ułamka kodu. Każde zadanie
zatrzymuje zero. Próbki tracą jego pełne kody, a wyniki w amperach pozostały
ułamek. `IPULSE` podaje zero w użyciu jako `zero`, a liczbę wyuczonych
aktualizacji jako `zn`.

Odwrócony napęd przewodzi na końcu okresu PWM. Obserwacja jest dopasowywana
do polecenia zapisanego przed poprzednim opadającym zboczem prądu, gdy licznik
PWM się zawija i zatrzaskuje compare. Historia ADC obejmuje 3,25 okresu PWM. Pomiar prądu zamyka się po potwierdzeniu
zbocza opadającego, bez czekania na następne ON. Prąd, wypełnienie i napięcie
używają tego samego przedziału między zboczami opadającymi, niezależnego od
zmiany wypełnienia. Zapisy w odległości do 100 µs od zbocza są niejednoznaczne
i odrzucane, podobnie jak niezgodne wypełnienie, błędne pomiary i wiek środka
ON co najmniej 25 ms.

Wzmocnienie wynosi 0,35 w jednostkach równoważnego nominalnego polecenia.
Korekta jest ograniczona do ±40 jednostek PWM i zmienia się najwyżej
1000 jednostek/s. Granice PID położenia uwzględniają ją przed krokiem PID.
Powtórzone obserwacje nie przeliczają błędu; brak sprzężenia sprowadza korektę
stopniowo do zera, a spoczynek lub stop zeruje ją od razu. Nie ma dodatkowej całki prądu.

## Badawczy profil regulacji

Opcjonalny profil pełnej kalibracji służy badaniom na stanowisku.
Zwykły start i reset nastaw zachowują domyślny limit skoku; zbudowanie lub wgranie firmware
nie włącza profilu badawczego.

Komendy stanowiska wybierają fizyczny limit skoku (`X13`), blokadę całki
zależną od ruchu (`X18`), wagę zadania (`X21`), górne pasmo całki (`X23`),
hamowanie rampy (`X24`) oraz pomoc podczas zejścia (`X25`, domyślnie wyłączona).
Pozostawiany udział korekty zejścia (`X26`) wynosi od 0,25 do 0,75,
domyślnie 0,4. Działa przy włączonej pomocy podczas zejścia (`X25`),
gdy dla celu nie ma wyuczonej korekty postoju. Opcje korzystają ze wspólnej ścieżki zadawania pozycji i zachowują limity
wyjścia oraz całki.

Przy zejściu pomoc zaczyna działać po zmierzonym ruchu o 0,3 punktu
procentowego. Wycofuje nadmiar ujemnej całki do korekty podtrzymania i kończy
się przy pierwszym wejściu w pasmo całki lub przekroczeniu celu. Dla tego
samego celu wewnątrz skoku można użyć wcześniej zmierzonej korekty po dwóch
sekundach stabilnego postoju bez nasycenia. Końce zakresu nie uczą tej
korekty. Stop, reset i przyjęte zmiany nastaw unieważniają obserwację.
Dla nieznanego celu pozostaje wybrany udział korekty.

Telemetria pokazuje `ibias`, `ianchor`, `ipart` i `iphase` dla zejścia oraz
`ihvalid`, `ihtar`, `ihbias` i `ireuse` dla zapamiętanej korekty postoju.
Profil badawczy wymaga osobnego odbioru sprzętowego przed użyciem jako
zwykłe ustawienia pracy.

## Dlaczego ograniczono wspomaganie dojazdu

Poniższe obserwacje stanowiskowe uzasadniają nastawy. Nie są kryteriami odbioru ani gwarancją wyniku dla nowego firmware.

Śledzone żądanie zatrzymane na szczycie
(np. pełny pedał) dojeżdża z pełną szybkością. Wspomaganie w górę rośnie do
`VP37_PWM_FF_MOTION_RATE_CAP_PERCENT_PER_S` (250%/s, nastawa `X5`), potem
pozostaje stałe. Przy wspomaganiu dla 300%/s nastawnik wyprzedzał rampę
u góry o 260-500 Hz i oscylował po rozgrzaniu; przy 250%/s wyprzedzenie
wynosiło około 150 Hz i ruch się uspokajał. Z filtrem okresu napędu
Adjustometera przeregulowanie dojazdu wynosiło 100-200 Hz i pozostawało
poniżej obszarów ujemnej sztywności.

Opcjonalny hamulec u góry `VP37_TOP_ARRIVAL_DECEL_PERCENT_PER_S2` (`X2`)
jest wyłączony. Przy 750%/s² spowalniał ostatnie 70% zakresu, a przy 3000%/s²
nadal opóźniał dojazd o 100 ms i pogłębiał późniejsze opadnięcie. Zwolnienie
samej rampy zwiększało wyprzedzenie.
