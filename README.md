# SoftArchX OS 2.0

---

##  Türkçe

### Proje Nedir?

SoftArchX OS, bir Arduino Uno üzerinde çalışan, seri port üzerinden komut alarak dosya oluşturabilen, düzenleyebilen ve saklayabilen küçük bir işletim sistemi deneyimidir. 16x2 karakter LCD ekran ile kullanıcıya görsel geri bildirim sağlar. Güç kesilse bile veriler kaybolmaz; EEPROM kalıcı depolama özelliği sayesinde dosyalar bir sonraki açılışta otomatik olarak geri yüklenir.

### Nasıl Çalışır?

Arduino, USB üzerinden bilgisayara bağlıdır. Arduino IDE'nin Seri Monitörü aracılığıyla komut yazılır. Arduino bu komutu okur, ilgili işlemi yapar ve sonucu hem LCD ekranda hem de (debug modu açıksa) Seri Monitörde gösterir.

Dosya içerikleri EEPROM/RAM'de ortak bir havuzda tutulur. Her dosya bu havuzdan ihtiyacı kadar yer alır; sabit blok sistemi yoktur. Bu sayede bir dosya çok kısa, diğeri çok uzun olabilir — toplam 600 byte'lık alan tüm dosyalar arasında dinamik olarak paylaşılır.

### Komutlar

| Komut | Açıklama |
|---|---|
| `OLUSTUR <ad>` | Yeni bir dosya oluşturur |
| `SIL <ad>` | Dosyayı siler |
| `DUZENLE <ad> <içerik>` | Dosyanın içeriğini günceller |
| `GORUNTULE <ad>` | İçeriği LCD'de kayan yazıyla gösterir |
| `LISTE` | Tüm dosyaları ve boyutlarını listeler |
| `ARA <kelime>` | İçeriklerde arama yapar |
| `BOYUT <ad>` | Dosyanın byte cinsinden boyutunu gösterir |
| `TEMIZLE` | Tüm dosyaları siler |
| `SISTEM` | Dosya sayısını ve boş havuz alanını gösterir |
| `DEBUG-MOD` | Debug modunu açar/kapatır |
| `LOG` | Son 3 işlemi gösterir (debug gerekli) |
| `AYARLAR -KaliciDosyaSaklama /on` | EEPROM kalıcı depolamayı açar |
| `AYARLAR -KaliciDosyaSaklama /off` | EEPROM kalıcı depolamayı kapatır |
| `SIFIRLA` | Cihazı fabrika ayarlarına döndürür, EEPROM'u temizler |
| `YARDIM` | Tüm komutları listeler |


### Bağlantı Şeması

Gerekli malzemeler: Arduino Uno, 16x2 LCD ekran, 10kΩ potansiyometre (kontrast için), breadboard ve jumper kablolar.

#### LCD → Arduino Uno

| LCD Pin | Pin Adı | Arduino Bağlantısı |
|---|---|---|
| 1 | VSS (GND) | GND |
| 2 | VDD (5V) | 5V |
| 3 | V0 (Kontrast) | Potansiyometre orta bacağı |
| 4 | RS | **Pin 7** |
| 5 | RW | GND |
| 6 | EN | **Pin 6** |
| 7–10 | D0–D3 | Bağlanmaz (4-bit mod) |
| 11 | D4 | **Pin 5** |
| 12 | D5 | **Pin 4** |
| 13 | D6 | **Pin 3** |
| 14 | D7 | **Pin 2** |
| 15 | LED+ (Arka ışık) | 5V (220Ω direnç üzerinden) |
| 16 | LED− (Arka ışık) | GND |

#### Potansiyometre Bağlantısı

Potansiyometrenin sol bacağı GND'ye, sağ bacağı 5V'a, orta bacağı (wiper) LCD'nin 3. pinine (V0/Kontrast) bağlanır. Potansiyometreyi çevirerek ekrandaki karakterlerin kontrastını ayarlayabilirsiniz.

> ⚠️ **Önemli Uyarı — Potansiyometre zorunludur!**
> Bu projede kullanılan LCD düz paralel bağlantılıdır ve kontrast voltajını (pin 3) dışarıdan almak **zorundadır**. Potansiyometre bağlanmazsa ekran ya tamamen beyaz (tüm kareler dolu) ya da tamamen boş görünür, hiçbir şey okunamaz. Bu durumda kodu değil potansiyometre bağlantısını kontrol edin.

> **Not:** LCD'nin RW pini GND'ye bağlanarak sadece yazma modu aktif edilir; bu pin 5V'a bağlanırsa LCD'den veri okunabilir ancak bu projede gerekli değildir.

### Teknik Özellikler

- **Platform:** Arduino Uno (ATmega328P)
- **RAM:** 2 KB SRAM — global `char[]` dizileri ile optimize edilmiş (~875 byte kullanılıyor)
- **Depolama:** 1 KB EEPROM — 698 byte kullanılıyor
- **Ekran:** 16x2 LCD (LiquidCrystal kütüphanesi, 6 pin bağlantı)
- **İletişim:** Seri port, 9600 baud
- **Dosya limiti:** En fazla 5 dosya
- **Toplam içerik alanı:** 600 byte (tüm dosyalar arasında dinamik paylaşım)
- **Maksimum dosya adı:** 14 karakter

### Geliştirme Süreci

Proje, sürümden sürüme birçok önemli iyileştirme geçirdi. İlk sürümlerde Arduino'nun `String` sınıfı kullanılıyordu; ancak bu sınıfın heap üzerinde dinamik bellek ayırması ve zamanla bellek parçalanması (fragmentation) yaratması nedeniyle derleme ve çalışma zamanı hataları ortaya çıktı. Tüm `String` değişkenleri `char[]` dizileriyle değiştirildi, sabit metinler `F()` makrosuyla Flash belleğe taşındı.

Sonraki aşamada sabit boyutlu dosya slotları yerine ortak havuz sistemi getirildi. Her sürümde de EEPROM magic byte'ı değiştirilerek eski formattaki verilerle çakışma önlendi.

---

##  English

### What is this project?

SoftArchX OS is a minimal operating system experience running on an Arduino Uno. It receives commands via serial port, allowing the user to create, edit, and store files. A 16x2 character LCD provides visual feedback. Thanks to EEPROM-based persistent storage, data survives power loss and is automatically reloaded on the next startup.

### How does it work?

The Arduino is connected to a computer via USB. Commands are typed through the Arduino IDE's Serial Monitor. The Arduino reads the command, performs the relevant operation, and displays the result on the LCD — and optionally on the Serial Monitor when debug mode is enabled.

File contents are stored in a shared pool in EEPROM/RAM. Each file takes only as much space as it needs — there are no fixed-size blocks. This means one file can be very short while another is long; the total 600-byte pool is dynamically shared among all files.

### Commands

| Command | Description |
|---|---|
| `OLUSTUR <name>` | Creates a new file |
| `SIL <name>` | Deletes a file |
| `DUZENLE <name> <content>` | Updates file content |
| `GORUNTULE <name>` | Displays content scrolling on LCD |
| `LISTE` | Lists all files and their sizes |
| `ARA <word>` | Searches content across all files |
| `BOYUT <name>` | Shows file size in bytes |
| `TEMIZLE` | Deletes all files |
| `SISTEM` | Shows file count and free pool space |
| `DEBUG-MOD` | Toggles debug mode on/off |
| `LOG` | Shows last 3 operations (debug required) |
| `AYARLAR -KaliciDosyaSaklama /on` | Enables EEPROM persistent storage |
| `AYARLAR -KaliciDosyaSaklama /off` | Disables EEPROM persistent storage |
| `SIFIRLA` | Factory reset — clears RAM and EEPROM |
| `YARDIM` | Lists all available commands |


### Wiring Diagram

Required components: Arduino Uno, 16x2 LCD display, 10kΩ potentiometer (for contrast), breadboard, and jumper wires.

#### LCD → Arduino Uno

| LCD Pin | Pin Name | Arduino Connection |
|---|---|---|
| 1 | VSS (GND) | GND |
| 2 | VDD (5V) | 5V |
| 3 | V0 (Contrast) | Potentiometer wiper |
| 4 | RS | **Pin 7** |
| 5 | RW | GND |
| 6 | EN | **Pin 6** |
| 7–10 | D0–D3 | Not connected (4-bit mode) |
| 11 | D4 | **Pin 5** |
| 12 | D5 | **Pin 4** |
| 13 | D6 | **Pin 3** |
| 14 | D7 | **Pin 2** |
| 15 | LED+ (Backlight) | 5V (via 220Ω resistor) |
| 16 | LED− (Backlight) | GND |

#### Potentiometer Wiring

Connect the left leg to GND, the right leg to 5V, and the middle leg (wiper) to LCD pin 3 (V0/Contrast). Turning the potentiometer adjusts the contrast of the characters on screen.

> ⚠️ **Important Warning — The potentiometer is required!**
> This project uses a plain parallel-wired LCD which **must** receive its contrast voltage (pin 3) from an external source. If the potentiometer is not connected, the screen will appear either completely white (all blocks filled) or completely blank and unreadable. If this happens, check the potentiometer connection rather than the code.

> **Note:** The LCD's RW pin is connected to GND to enable write-only mode. Connecting it to 5V would allow reading from the LCD, but this is not needed in this project.

### Technical Specifications

- **Platform:** Arduino Uno (ATmega328P)
- **RAM:** 2 KB SRAM — optimized with global `char[]` arrays (~875 bytes used)
- **Storage:** 1 KB EEPROM — 698 bytes used
- **Display:** 16x2 LCD (LiquidCrystal library, 6-pin connection)
- **Communication:** Serial port at 9600 baud
- **File limit:** Up to 5 files
- **Total content space:** 600 bytes (dynamically shared among all files)
- **Maximum filename length:** 14 characters

### Development Journey

The project went through several important improvements across versions. Early versions used Arduino's `String` class, but its dynamic heap allocation caused memory fragmentation over time, leading to compilation errors and runtime crashes. All `String` variables were replaced with `char[]` arrays, and constant strings were moved to Flash memory using the `F()` macro.

In later stages, fixed-size file slots were replaced with the dynamic shared pool system. Each version also updated the EEPROM magic byte to prevent conflicts with data written in a previous format.
