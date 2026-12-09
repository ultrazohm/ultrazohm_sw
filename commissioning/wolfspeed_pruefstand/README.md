# Prüfstandsinbetriebnahme Wolfspeed-Umrichter – Siemens 1C4164B

Branch: `feature/SIEMENS_1C4164B_Control_Module_commissioning`
Stand: 09.12.2026

## 1 Aufbau

| Komponente | Konfiguration |
|---|---|
| Steuerung | UltraZohm, Baremetal R5, Bitstream aus Project Wizard |
| Umrichter | Wolfspeed-Board (v2.0) an **D2** (`inverter_adapter_d2`), PWM-Block `project_wizard_pwm_2l_0` |
| PWM / ISR | 10 kHz / 10 kHz (`isr_samplerate_s = 100 µs`) |
| Strommessung | Phasenströme `MOTOR_CURRENT_2_SI = 0.03993 A/LSB`, Offsetkalibrierung über 1000 Samples im Running-State |
| Zwischenkreis | ADC A1 CH3, `DC_VOLTAGE_2_SI = 0.003764`, Speisung über B6-Diodengleichrichter (≈ 578 V, 300-Hz-Welligkeit sichtbar) |
| Temperatur | PWM-Duty-Auswertung Wolfspeed-Board an D1 DIG14 |
| Drehgeber | Inkrementalgeber 1024 Striche (4096 Inkremente/U) an **D5_2**. D5_1 und D5_3 sind instanziiert, aber **nicht angeschlossen** |
| Maschine | Siemens 1C4164B, ASM, p = 2 |

Maschinenparameter (`motor_config.h`, `MOTOR_CONFIG_SIEMENS_1C4164B`):

| R_s | R_r | L_m | L_σs | L_σr | Ψ_rated | J |
|---|---|---|---|---|---|---|
| 178,5 mΩ | 122,4 mΩ | 52,1 mH | 1,48 mH | 2,23 mH | 1,0 Vs | 0,099 kg·m² |

Schutz- und U/f-Parameter im Stand vom 26.11.:
`vdc_max_v = 700 V`, `vdc_min_v = 50 V`, `MOTOR_Protection_phase_max_A = 50 A`, `MOTOR_Speed_max_rpm = 1800`,
U/f mit 8 V/Hz + 1 V Boost (Effektivwert verkettet), Rampe 1 Hz/s.

## 2 Chronik

| Datum | Schritt |
|---|---|
| 05.08. | U/f und PMSM-Regelung mit Wizard-Bitstream lauffähig |
| 11.08. | FOC mit dokumentiertem IM-Modul (Kalman-Beobachter, Resonanzregler) |
| 13.08. | Drehzahlregler ergänzt; Siemens 1LA7073 läuft mit U/f und FOC |
| 14.08. | Umstellung auf 1C4164B, Temperaturanzeige und User-LED |
| 17.08. | CAN (Hioki PW8001), Duty-Summe in JavaScope |
| 26.08. | Auslesen aller drei Encoderkanäle D5_1 bis D5_3 zur Fehlersuche |
| 26.11. | Prüfstandstest U/f 2 Hz / 5 Hz (Log `2611_2-5hz_uf`, s. Abschnitt 3); Schutzgrenzen angepasst, Drehzahl immer aus dem Encoder |
| 09.12. | D5_2 als Rückführung festgelegt, Winkelskalierung korrigiert, PLL parallel ergänzt (s. Abschnitt 4) |

## 3 Messung 26.11.2026 – `javascope/2611_2-5hz_uf.csv`

158 s bei 10 kHz, U/f im Leerlauf. Ablauf: 12 s Stillstand → Rampe auf 2 Hz → 2-Hz-Plateau (16–34 s) → Rampe auf 5 Hz → 5-Hz-Plateau (40–158 s).

![Übersicht](2611_2-5hz_uf_overview.png)

### Ergebnisse je Plateau

| Größe | 2 Hz | 5 Hz |
|---|---|---|
| U_ph,soll (Amplitude) | 13,88 V | 33,48 V (= (8·5+1) V · √(2/3)) |
| Phasenstrom Grundschwingung | 19,1 A (13,5 A_eff) | 20,8 A (14,7 A_eff) |
| Unsymmetrie Amplitude / Winkel | < 0,3 % / ±0,4° | < 0,4 % / ±0,4° |
| 5. Harmonische (25 Hz bei 5 Hz) | – | 0,12 A (0,6 %) |
| cos φ (Sollspannung vs. Strom) | 0,40 | 0,23 |
| P (aus Sollspannung) | ≈ 160 W | ≈ 240 W |
| \|Z\| → L_s,eq | 0,73 Ω → 56 mH | 1,61 Ω → 51 mH |
| Synchrondrehzahl | 60 rpm | 150 rpm |
| `im_speed_rpm` (Encoder-IP) Mittel / σ / Spitze-Spitze | 59,58 / 1,30 / 9,4 rpm | 149,10 / 3,83 / 29,1 rpm |
| Drehzahl aus Encoderposition (PLL 20 Hz) Mittel / σ | 59,58 / 0,26 rpm | 149,44 / 0,20 rpm |
| U_dc | 578,5 V | 577,7 V |
| Temperatur Umrichter | 37,3 °C (konstant) | 37,3 °C |

### Bewertung

1. **Umrichter, Strommessung und U/f-Kennlinie funktionieren.** Die Ströme sind sinusförmig, symmetrisch und oberschwingungsarm. Die Stromoffsets nach der Kalibrierung liegen bei +0,18 / −0,21 / −0,02 A (≈ 1 % der Amplitude).
2. **Das Maschinenmodell passt.** Aus Sollspannung und Strom ergibt sich L_s,eq = 51–56 mH, das Modell sagt L_m + L_σs = 53,6 mH. Bei 5 Hz liegt der Fluss damit bei etwa Nennfluss (≈ 1 Vs). Die Maschine läuft im Leerlauf also mit Magnetisierungsstrom. Die Restwirkleistung (≈ 125 W bei 5 Hz) enthält Eisen- und Reibungsverluste, ist aber durch den Totzeitfehler überschätzt, weil mit der Sollspannung gerechnet wurde.
3. **Keine niederfrequenten Pendelschwingungen.** Im Drehzahlspektrum gibt es bei 2,5 Hz und 5 Hz nur Anteile ≤ 0,12 rpm. Der offene U/f-Betrieb ist bei 2 Hz und 5 Hz stabil.
4. **Encoder: nur D5_2 liefert Signale.** D5_1 und D5_3 stehen konstant bei 4096 mit ω = 0. D5_2 zählt bei positiver Drehzahl **rückwärts** (deshalb das Minus in `im_speed_rpm`).
5. **Die Welligkeit der IP-Drehzahl ist ein Messartefakt.** Sie ist winkelsynchron mit Ordnung 26 (und 26k+1) pro mechanischer Umdrehung, also 25,8 Hz bei 2 Hz und 64,8 Hz bei 5 Hz. Mit J = 0,099 kg·m² wären für ±7 rpm bei 65 Hz rund 30 Nm Wechselmoment nötig, im Leerlauf ist das nicht plausibel. Die aus der Position berechnete Drehzahl ist um den Faktor 5–19 ruhiger.
6. **Die IP-Drehzahl liegt 0,23 % unter der Positionsdrehzahl** (149,10 statt 149,44 rpm). Bezogen auf die Positionsdrehzahl beträgt der Schlupf 0,37 %, mit der IP-Drehzahl wären es 0,60 %.
7. **Die geloggte Position läuft von 2 bis 4096.** Die Werte 0 und 1 kommen nicht vor, am Überlauf springt die Position also um 2 Inkremente.
8. `IM_PHASE_CURRENT_SUM_A` ist im Log durchgehend 0. Die Diagnose wird im U/f-Modus nur mit aktiviertem U/f-Beobachter berechnet. Das ist kein Hardwarefehler.

## 4 Softwareänderungen 09.12.2026

* **D5_1/D5_3-Debugging zurückgenommen** (Commit `2829b24c8`): kein Auslesen im ISR mehr, keine JavaScope-Kanäle und keine `*_javascope`-Variablen. Die IP-Instanzen aus dem Project Wizard bleiben bestehen.
* **D5_2 als Rückführung** für Drehzahl (`im_speed_rpm`, unverändert) und mechanischen Winkel (`rotor_mechanical_angle_rad` → `uz_im_control`).
* **Geber-Strichzahl je Maschine:** `MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN` steht im jeweiligen Maschinenblock (1C4164B: 1024, 1LA7073: 5000) und wird in `d5_adapter_init.c` verwendet. Für die 1LA7073 ist der Wert per `Log_2026-12-09_14-19-00` verifiziert: Die Drehzahlwelligkeit einmal pro Umdrehung liegt bei 1,94 Hz, gezählt wurden 38 933 Inkremente/s, das ergibt ≈ 20 000 Inkremente pro Umdrehung.
* **Winkelskalierung korrigiert:** `MOTOR_ENCODER_INCREMENTS_PER_MECHANICAL_TURN` von 1024 auf **4096** (1024 Striche × 4). Vorher lief der berechnete mechanische Winkel 4× zu schnell. Er wird in `uz_im_control` nur für die Diagnosegrößen `rotor_electrical_angle_rad` und `flux_rotor_angle_difference_rad` genutzt, die Feldorientierung selbst verwendet den Beobachterwinkel.
* **Winkelrichtung gespiegelt:** Der Winkel steigt jetzt bei positiver Drehzahl, passend zum Vorzeichen von `im_speed_rpm` und zum Flusswinkel.
* **`uz_pos_to_speed_pll` parallel:** Eingang ist der D5_2-Winkel, Ausgang `im_speed_pll_rpm`. Die PLL läuft in jedem ISR, unabhängig vom Zustand, und wird von der Regelung noch nicht verwendet. Parameter in `motor_config.h`: **f_n = 50 Hz, d = 1 → kp = 628,3, ki = 98 696** (Default aus `pos_to_speed_pll.rst`). Zum Vergleich die Offline-Nachrechnung des generierten PLL-Codes auf dem Log 2611:

  | f_n | σ bei 5 Hz | Spitze-Spitze bei 5 Hz |
  |---|---|---|
  | 10 Hz | 0,11 rpm | 0,7 rpm |
  | 20 Hz | 0,20 rpm | 1,4 rpm |
  | **50 Hz (Default, aktiv)** | **0,71 rpm** | **4,6 rpm** |
  | Encoder-IP zum Vergleich | 3,83 rpm | 29,1 rpm |

* **JavaScope:** Die D5_2-Debugkanäle (Position, ω, θ_el, Index samt `*_javascope`-Hilfsvariablen) sind entfernt. Neue Observables sind `IM_ROTOR_MECHANICAL_ANGLE_RAD` (29) und `IM_SPEED_PLL_RPM` (30). Die Drehzahl bleibt `IM_SPEED_RPM` (8). `properties.ini` CH15–CH20: mechanischer Winkel, PLL-Drehzahl, U/f-Spannung, U_dc gefiltert, ISR-Laufzeit, ISR-Periode.

## 5 Offene Punkte / nächste Schritte

1. **Am Prüfstand verifizieren:** `IM_ROTOR_MECHANICAL_ANGLE_RAD` muss ein Sägezahn 0 → 2π sein, einmal pro Umdrehung und steigend bei positiver Frequenz. `IM_SPEED_PLL_RPM` muss im Mittel `IM_SPEED_RPM` entsprechen. Die ISR-Laufzeit (`ISR_ExecTime_us`) mit PLL prüfen, die PLL kostet 4× sinf/cosf pro Zyklus.
2. **PLL-Einrastvorgang:** Nach dem Booten rastet die PLL vom Winkel 0 auf die aktuelle Position ein. Im Log-Replay entstand dabei eine Spitze bis ≈ 1270 rpm, nach ≈ 50 ms lag der Wert unter 100 rpm und nach ≈ 80 ms unter 5 rpm. Unkritisch, solange `im_speed_pll_rpm` nicht in Regelung oder Schutz verwendet wird.
3. **0,23 % Drehzahlabweichung** zwischen IP und Position klären: `ip_core_frequency_Hz = 100 MHz` mit dem tatsächlichen PL-Takt in `xparameters.h` abgleichen.
4. **Position 2…4096** (Werte 0/1 fehlen): Offset- und Überlauflogik von `position_wOffset` bzw. den Indeximpuls prüfen, bevor der Winkel für die FOC benötigt wird.
5. **Ordnung 26 im Encodersignal:** Kupplung und Geberanbau prüfen. Für die Drehzahlregelung die PLL-Drehzahl als Rückführung erwägen.
6. **Kommentar in `motor_config.h` bereinigen:** Dort steht „delta-connected at 230 V“, gerechnet wird aber mit 8 V/Hz (400 V / 50 Hz). Strom und Fluss passen zum Modell, trotzdem vor Frequenzen über ≈ 25 Hz mit dem Typenschild abgleichen.
7. Danach: U/f-Hochlauf bis 50 Hz, Beobachter im U/f-Betrieb aktivieren, dann FOC mit Drehzahlregler.

## Auswertung reproduzieren

Die Kennzahlen in Abschnitt 3 stammen aus pandas/NumPy-Auswertungen des CSV: Plateau-Mittelwerte, FFT mit Hanning-Fenster, Grundschwingungsprojektion von (Duty − 0,5)·U_dc und i_abc sowie eine 1:1-Python-Nachbildung von `uz_codegen_pos_to_speed_pll_step()` auf `ENCODER_D5_2_POSITION_WITH_OFFSET`.
