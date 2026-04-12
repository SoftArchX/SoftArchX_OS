//Yazılımımızı kullandığınız için teşekkür ederiz! Ayrıntılı bilgi için https://github.com/SoftArchX/SoftArchX_OS adresinden yeni hata düzeltmelerinden faydalabilirsiniz! E-posta: tech.nuri46@gmail.com
//SoftArchX tarafından bu yazılım yazılmıştır. Tarih: 04.2026
//Bu yazılım açık kaynaklıdır. Ayrıntılı bilgi için https://github.com/SoftArchX/SoftArchX_OS


//Thank you for using our software! For detailed information, you can benefit from the new bug fixes at https://github.com/SoftArchX/SoftArchX_OS . Email for Communication: tech.nuri46@gmail.com
//This software was written by SoftArchX. Date: 04.2026
//This software is open source. For more information, please visit https://github.com/SoftArchX/SoftArchX_OS



// SoftArchX OS 2.0
//
// SRAM tahmini:
//   icerikHavuzu     : 600 B
//   dosyaAdlari      :  75 B
//   logKayitlari     :  72 B  (3x24)
//   komutTampon      :  48 B
//   icerikOffset/Uzn :  20 B
//   gbuf + misc      :  ~60 B
//   Toplam global    : ~875 B  → ~1173 B stack bosluğu
//
// EEPROM haritasi (toplam 698 B <= 1024):
//   Addr  0      : Magic (0xAD)
//   Addr  1      : Ayarlar (bit0 = kaliciDosyaSaklama)
//   Addr  2      : dosyaSayisi
//   Addr  3..77  : Dosya adlari  5x15 = 75 B
//   Addr 78..87  : icerikOffset  5x2  = 10 B
//   Addr 88..97  : icerikUzunluk 5x2  = 10 B
//   Addr 98..697 : icerikHavuzu       = 600 B

#include <LiquidCrystal.h>
#include <EEPROM.h>

void komutIsle(char *girdi); // on bildirim

LiquidCrystal lcd(7, 6, 5, 4, 3, 2);

// --- Sabitler ---
#define EEPROM_MAGIC           0xAD   // Her format degisiminde artir
#define LED_PIN                13     // Arduino Uno yerlesik LED (pin 13, harici baglanti gerekmez)
#define EEPROM_MAGIC_ADDR      0
#define EEPROM_SETTINGS_ADDR   1
#define EEPROM_FILECOUNT_ADDR  2
#define EEPROM_NAMES_START     3
#define EEPROM_OFFSET_START    78
#define EEPROM_LENGTH_START    88
#define EEPROM_HAVUZ_START     98

#define MAX_DOSYA              5
#define NAME_SIZE              15
#define HAVUZ_BOYUTU           600
#define KOMUT_BUF              200
#define LOG_SIZE               24

// --- Global RAM ---
char     dosyaAdlari[MAX_DOSYA][NAME_SIZE];
char     icerikHavuzu[HAVUZ_BOYUTU];
uint16_t icerikOffset[MAX_DOSYA];
uint16_t icerikUzunluk[MAX_DOSYA];
int      dosyaSayisi        = 0;
bool     debugMod           = false;
bool     kaliciDosyaSaklama = false;

char    komutTampon[KOMUT_BUF];
uint8_t komutUzunluk = 0;
char    logKayitlari[3][LOG_SIZE];
char    gbuf[18]; // paylaşımlı tampon — stack baskısını azaltır

// ============================================================
// HAVUZ
// ============================================================

uint16_t havuzKullanilan() {
  uint16_t toplam = 0;
  for (int i = 0; i < dosyaSayisi; i++) {
    uint16_t parca = icerikUzunluk[i] + 1;
    if (toplam + parca > HAVUZ_BOYUTU) return HAVUZ_BOYUTU;
    toplam += parca;
  }
  return toplam;
}

uint16_t havuzBos() {
  uint16_t k = havuzKullanilan();
  return (k < HAVUZ_BOYUTU) ? HAVUZ_BOYUTU - k : 0;
}

void havuzSikistir() {
  uint16_t yazPos = 0;
  for (int i = 0; i < dosyaSayisi; i++) {
    uint16_t uzun = icerikUzunluk[i];
    if (yazPos + uzun + 1 > HAVUZ_BOYUTU) {
      uzun = (HAVUZ_BOYUTU > yazPos + 1) ? HAVUZ_BOYUTU - yazPos - 1 : 0;
      icerikUzunluk[i] = uzun;
    }
    if (uzun == 0) {
      icerikOffset[i]      = yazPos;
      icerikHavuzu[yazPos] = '\0';
      yazPos++;
    } else {
      if (icerikOffset[i] != yazPos)
        memmove(icerikHavuzu + yazPos, icerikHavuzu + icerikOffset[i], uzun + 1);
      icerikOffset[i] = yazPos;
      yazPos += uzun + 1;
    }
  }
}

char* dosyaIcerigi(int i) {
  if (icerikOffset[i] < HAVUZ_BOYUTU)
    return icerikHavuzu + icerikOffset[i];
  return icerikHavuzu;
}

// ============================================================
// EEPROM
// ============================================================

void eepromU16Yaz(int addr, uint16_t val) {
  EEPROM.update(addr,     (uint8_t)(val >> 8));
  EEPROM.update(addr + 1, (uint8_t)(val & 0xFF));
}

uint16_t eepromU16Oku(int addr) {
  return ((uint16_t)EEPROM.read(addr) << 8) | EEPROM.read(addr + 1);
}

void eepromStrYaz(int addr, const char *str, int maxLen) {
  int i;
  for (i = 0; i < maxLen - 1 && str[i]; i++)
    EEPROM.update(addr + i, (uint8_t)str[i]);
  EEPROM.update(addr + i, 0x00);
}

void eepromStrOku(int addr, char *buf, int maxLen) {
  for (int i = 0; i < maxLen - 1; i++) {
    uint8_t c = EEPROM.read(addr + i);
    if (c == 0x00 || c == 0xFF) { buf[i] = '\0'; return; }
    buf[i] = (char)c;
  }
  buf[maxLen - 1] = '\0';
}

void eepromAyarKaydet() {
  EEPROM.update(EEPROM_MAGIC_ADDR,    EEPROM_MAGIC);
  EEPROM.update(EEPROM_SETTINGS_ADDR, kaliciDosyaSaklama ? 0x01 : 0x00);
}

void eepromKaydet() {
  if (!kaliciDosyaSaklama) return;
  havuzSikistir();
  EEPROM.update(EEPROM_MAGIC_ADDR,     EEPROM_MAGIC);
  EEPROM.update(EEPROM_SETTINGS_ADDR,  0x01);
  EEPROM.update(EEPROM_FILECOUNT_ADDR, (uint8_t)dosyaSayisi);
  for (int i = 0; i < MAX_DOSYA; i++) {
    eepromStrYaz(EEPROM_NAMES_START  + i * NAME_SIZE, dosyaAdlari[i], NAME_SIZE);
    eepromU16Yaz(EEPROM_OFFSET_START + i * 2, icerikOffset[i]);
    eepromU16Yaz(EEPROM_LENGTH_START + i * 2, icerikUzunluk[i]);
  }
  uint16_t k = havuzKullanilan();
  for (uint16_t i = 0; i < k; i++)
    EEPROM.update(EEPROM_HAVUZ_START + i, (uint8_t)icerikHavuzu[i]);
}

void eepromYukle() {
  if (EEPROM.read(EEPROM_MAGIC_ADDR) != EEPROM_MAGIC) {
    kaliciDosyaSaklama = false;
    return;
  }
  kaliciDosyaSaklama = (EEPROM.read(EEPROM_SETTINGS_ADDR) & 0x01) != 0;
  if (!kaliciDosyaSaklama) return;

  uint8_t cnt = EEPROM.read(EEPROM_FILECOUNT_ADDR);
  dosyaSayisi = (cnt <= MAX_DOSYA) ? (int)cnt : 0;

  for (int i = 0; i < MAX_DOSYA; i++) {
    eepromStrOku(EEPROM_NAMES_START + i * NAME_SIZE, dosyaAdlari[i], NAME_SIZE);
    uint16_t off = eepromU16Oku(EEPROM_OFFSET_START + i * 2);
    uint16_t uzn = eepromU16Oku(EEPROM_LENGTH_START + i * 2);
    if (off >= HAVUZ_BOYUTU) off = 0;
    if (uzn >= HAVUZ_BOYUTU || off + uzn >= HAVUZ_BOYUTU) uzn = 0;
    icerikOffset[i]  = off;
    icerikUzunluk[i] = uzn;
  }

  uint16_t k = havuzKullanilan();
  if (k > HAVUZ_BOYUTU) k = HAVUZ_BOYUTU;
  for (uint16_t i = 0; i < k; i++)
    icerikHavuzu[i] = (char)EEPROM.read(EEPROM_HAVUZ_START + i);

  havuzSikistir();
}

// ============================================================
// YARDIMCI
// ============================================================

// LED: girdi/cikti ve dosya degisimlerinde kisa yanip soner
void ledBlink(int adet, int sure) {
  for (int i = 0; i < adet; i++) {
    digitalWrite(LED_PIN, HIGH); delay(sure);
    digitalWrite(LED_PIN, LOW);  if (i < adet-1) delay(sure);
  }
}

void lcdSat0(const char *sat) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(sat);
  if (debugMod) {
    lcd.setCursor(15, 0);
    lcd.print('D');
    Serial.println(sat);
  }
}

void lcdIkiSatir(const char *sat0, const char *sat1) {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(sat0);
  lcd.setCursor(0, 1); lcd.print(sat1);
}

void progressBar(int ms) {
  // Sabit 16 adim, yerel dizi yok — gbuf kullan
  for (int i = 0; i <= 16; i++) {
    for (int j = 0; j < 16; j++) gbuf[j] = (j < i) ? '#' : '-';
    gbuf[16] = '\0';
    lcd.setCursor(0, 1); lcd.print(gbuf);
    delay(ms);
  }
}

void logEkle(const char *komut, const char *hedef, bool basarili) {
  memmove(logKayitlari[0], logKayitlari[1], LOG_SIZE);
  memmove(logKayitlari[1], logKayitlari[2], LOG_SIZE);
  char *p = logKayitlari[2];
  strncpy(p, komut, LOG_SIZE - 1); p[LOG_SIZE - 1] = '\0';
  size_t kalan = LOG_SIZE - 1 - strlen(p);
  if (kalan > 2 && hedef && hedef[0]) {
    strncat(p, " ",   kalan); kalan--;
    strncat(p, hedef, kalan);
    kalan = (kalan > strlen(hedef)) ? kalan - strlen(hedef) : 0;
  }
  if (strlen(p) < (size_t)(LOG_SIZE - 4))
    strncat(p, basarili ? " ->1" : " ->0", 4);
}

void strToUpperBuf(char *buf) {
  for (int i = 0; buf[i]; i++)
    if (buf[i] >= 'a' && buf[i] <= 'z') buf[i] -= 32;
}

// ============================================================
// SETUP & LOOP
// ============================================================

void setup() {
  Serial.begin(9600);
  lcd.begin(16, 2);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  for (int i = 0; i < MAX_DOSYA; i++) {
    dosyaAdlari[i][0] = '\0';
    icerikOffset[i]   = 0;
    icerikUzunluk[i]  = 0;
  }
  memset(icerikHavuzu, 0, HAVUZ_BOYUTU);
  for (int i = 0; i < 3; i++) logKayitlari[i][0] = '\0';
  komutTampon[0] = '\0';
  komutUzunluk   = 0;

  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(F("SoftArchX OS 2.0"));
  for (int i = 0; i < 4; i++) {
    lcd.setCursor(0, 1); lcd.print(F("Baslatiliyor"));
    for (int j = 0; j < i; j++) lcd.print('.');
    delay(600);
  }

  eepromYukle();

  if (kaliciDosyaSaklama) {
    snprintf(gbuf, sizeof(gbuf), "%d dosya yuklendi", dosyaSayisi);
    lcdIkiSatir("EEPROM:ACIK", gbuf);
    delay(1500);
  }
  lcd.clear(); lcd.print(F("Sistem Hazir"));
}

void loop() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (komutUzunluk > 0) {
        komutTampon[komutUzunluk] = '\0';
        komutIsle(komutTampon);
        komutUzunluk = 0;
      }
    } else {
      if (komutUzunluk < KOMUT_BUF - 1)
        komutTampon[komutUzunluk++] = c;
    }
  }
}

// ============================================================
// KOMUT ISLEME
// ============================================================

void komutIsle(char *girdi) {
  while (*girdi == ' ') girdi++;
  int gLen = strlen(girdi);
  while (gLen > 0 && (girdi[gLen-1] == ' ' || girdi[gLen-1] == '\r'))
    girdi[--gLen] = '\0';
  if (gLen == 0) return;

  char  komutAdi[16];
  char *parametre;
  char *bosluk = strchr(girdi, ' ');
  if (!bosluk) {
    strncpy(komutAdi, girdi, 15); komutAdi[15] = '\0';
    parametre = girdi + gLen;
  } else {
    int kLen = bosluk - girdi; if (kLen > 15) kLen = 15;
    strncpy(komutAdi, girdi, kLen); komutAdi[kLen] = '\0';
    parametre = bosluk + 1;
    while (*parametre == ' ') parametre++;
  }
  strToUpperBuf(komutAdi);

  // OLUSTUR
  if (strcmp(komutAdi, "OLUSTUR") == 0) {
    if (!*parametre) { lcdSat0("Ad bos olamaz"); return; }
    if (dosyaSayisi >= MAX_DOSYA) {
      lcdSat0("Limit doldu"); logEkle("OLUSTUR", parametre, false); return;
    }
    uint16_t yeniOff = havuzKullanilan();
    if (yeniOff + 1 > HAVUZ_BOYUTU) {
      lcdSat0("Havuz dolu"); logEkle("OLUSTUR", parametre, false); return;
    }
    strncpy(dosyaAdlari[dosyaSayisi], parametre, NAME_SIZE - 1);
    dosyaAdlari[dosyaSayisi][NAME_SIZE - 1] = '\0';
    icerikOffset[dosyaSayisi]  = yeniOff;
    icerikUzunluk[dosyaSayisi] = 0;
    icerikHavuzu[yeniOff]      = '\0';
    dosyaSayisi++;
    snprintf(gbuf, sizeof(gbuf), "Olustur:%.7s", parametre);
    lcdSat0(gbuf);
    logEkle("OLUSTUR", parametre, true);
    ledBlink(2, 80); // dosya olusturuldu
    eepromKaydet();
  }

  // SIL
  else if (strcmp(komutAdi, "SIL") == 0) {
    bool bulundu = false;
    for (int i = 0; i < dosyaSayisi; i++) {
      if (strcmp(dosyaAdlari[i], parametre) == 0) {
        for (int j = i; j < dosyaSayisi - 1; j++) {
          memcpy(dosyaAdlari[j], dosyaAdlari[j+1], NAME_SIZE);
          icerikOffset[j]  = icerikOffset[j+1];
          icerikUzunluk[j] = icerikUzunluk[j+1];
        }
        dosyaAdlari[dosyaSayisi-1][0] = '\0';
        icerikOffset[dosyaSayisi-1]   = 0;
        icerikUzunluk[dosyaSayisi-1]  = 0;
        dosyaSayisi--;
        havuzSikistir();
        bulundu = true;
        snprintf(gbuf, sizeof(gbuf), "Sil:%.11s", parametre);
        lcdSat0(gbuf);
        logEkle("SIL", parametre, true);
        ledBlink(3, 60); // dosya silindi
        eepromKaydet();
        break;
      }
    }
    if (!bulundu) { lcdSat0("Sil HATA"); logEkle("SIL", parametre, false); }
  }

  // LISTE
  else if (strcmp(komutAdi, "LISTE") == 0) {
    lcd.clear(); lcd.print(F("Liste..."));
    progressBar(150);
    ledBlink(1, 80); // liste goruntulendi
    if (dosyaSayisi == 0) { lcd.clear(); lcd.print(F("Bos")); }
    else {
      for (int i = 0; i < dosyaSayisi; i++) {
        snprintf(gbuf, sizeof(gbuf), "%dB", (int)icerikUzunluk[i]);
        lcdIkiSatir(dosyaAdlari[i], gbuf);
        delay(1500);
        if (debugMod) {
          Serial.print(dosyaAdlari[i]);
          Serial.print(F(" (")); Serial.print(icerikUzunluk[i]); Serial.println(F("B)"));
        }
      }
    }
  }

  // LOG
  else if (strcmp(komutAdi, "LOG") == 0) {
    if (!debugMod) { lcd.clear(); lcd.print(F("Log kapali")); return; }
    lcd.clear(); lcd.print(F("Log kayitlari")); delay(1000);
    for (int i = 0; i < 3; i++) {
      if (logKayitlari[i][0]) {
        strncpy(gbuf, logKayitlari[i], 16); gbuf[16] = '\0';
        lcdIkiSatir("Log:", gbuf);
        delay(2000);
        Serial.println(logKayitlari[i]);
      }
    }
  }

  // DUZENLE
  else if (strcmp(komutAdi, "DUZENLE") == 0) {
    char *sp = strchr(parametre, ' ');
    if (!sp) { lcdSat0("Duzen HATA"); logEkle("DUZENLE", parametre, false); return; }
    *sp = '\0';
    char *dosyaAdi   = parametre;
    char *yeniIcerik = sp + 1;
    uint16_t yeniUzun = (uint16_t)strlen(yeniIcerik);

    bool bulundu = false;
    for (int i = 0; i < dosyaSayisi; i++) {
      if (strcmp(dosyaAdlari[i], dosyaAdi) == 0) {
        icerikUzunluk[i] = 0;
        havuzSikistir();
        uint16_t bos = havuzBos();
        if (bos == 0) { lcdSat0("Havuz dolu"); logEkle("DUZENLE", dosyaAdi, false); return; }
        if (yeniUzun >= bos) {
          yeniUzun = bos - 1;
          Serial.print(F("UYARI: kisaltildi max "));
          Serial.print(yeniUzun); Serial.println(F(" kar"));
        }
        uint16_t yeniOff = havuzKullanilan();
        icerikOffset[i]  = yeniOff;
        icerikUzunluk[i] = yeniUzun;
        strncpy(icerikHavuzu + yeniOff, yeniIcerik, yeniUzun);
        icerikHavuzu[yeniOff + yeniUzun] = '\0';
        bulundu = true;
        snprintf(gbuf, sizeof(gbuf), "Duzen:%.9s", dosyaAdi);
        lcdSat0(gbuf);
        logEkle("DUZENLE", dosyaAdi, true);
        ledBlink(2, 80); // dosya duzenlendi
        eepromKaydet();
        break;
      }
    }
    if (!bulundu) { lcdSat0("Duzen HATA"); logEkle("DUZENLE", dosyaAdi, false); }
  }

  // GORUNTULE
  else if (strcmp(komutAdi, "GORUNTULE") == 0) {
    bool bulundu = false;
    for (int i = 0; i < dosyaSayisi; i++) {
      if (strcmp(dosyaAdlari[i], parametre) == 0) {
        snprintf(gbuf, sizeof(gbuf), "Gor:%.11s", dosyaAdlari[i]);
        lcd.clear(); lcd.setCursor(0, 0); lcd.print(gbuf);
        char *icerik = dosyaIcerigi(i);
        int uzun = (int)icerikUzunluk[i];
        if (uzun == 0) {
          lcd.setCursor(0, 1); lcd.print(F("(bos)"));
          if (debugMod) Serial.println(F("(bos)"));
        } else if (uzun <= 16) {
          lcd.setCursor(0, 1); lcd.print(icerik);
          if (debugMod) Serial.println(icerik);
        } else {
          // LCD: karakter karakter kayan yazi (uzatilmis bekleme)
          for (int pos = 0; pos <= uzun - 16; pos++) {
            strncpy(gbuf, icerik + pos, 16); gbuf[16] = '\0';
            lcd.setCursor(0, 1); lcd.print(gbuf);
            delay(700);
          }
          // Serial: sadece debug modda tam icerigi goster
          if (debugMod) {
            Serial.print(F("["));
            Serial.print(dosyaAdlari[i]);
            Serial.print(F("] ("));
            Serial.print(uzun);
            Serial.println(F("B):"));
            Serial.println(icerik);
          }
        }
        ledBlink(1, 80); // icerik goruntulendi
        logEkle("GORUNTULE", parametre, true);
        bulundu = true; break;
      }
    }
    if (!bulundu) { lcdSat0("Gor HATA"); logEkle("GORUNTULE", parametre, false); }
  }

  // ARA
  else if (strcmp(komutAdi, "ARA") == 0) {
    bool bulundu = false;
    for (int i = 0; i < dosyaSayisi; i++) {
      if (strstr(dosyaIcerigi(i), parametre)) {
        lcdIkiSatir("Bulundu:", dosyaAdlari[i]);
        delay(1500);
        if (debugMod) { Serial.print(F("ARA -> ")); Serial.println(dosyaAdlari[i]); }
        bulundu = true;
      }
    }
    if (!bulundu) lcdSat0("Bulunamadi");
    else ledBlink(1, 80); // arama sonucu bulundu
    logEkle("ARA", parametre, bulundu);
  }

  // BOYUT
  else if (strcmp(komutAdi, "BOYUT") == 0) {
    bool bulundu = false;
    for (int i = 0; i < dosyaSayisi; i++) {
      if (strcmp(dosyaAdlari[i], parametre) == 0) {
        snprintf(gbuf, sizeof(gbuf), "%dB", (int)icerikUzunluk[i]);
        lcdIkiSatir("Boyut:", gbuf);
        if (debugMod) {
          Serial.print(F("BOYUT ")); Serial.print(parametre);
          Serial.print(F(" -> ")); Serial.println(gbuf);
        }
        ledBlink(1, 80); // boyut goruntulendi
        bulundu = true; logEkle("BOYUT", parametre, true); break;
      }
    }
    if (!bulundu) { lcdSat0("Boyut HATA"); logEkle("BOYUT", parametre, false); }
  }

  // TEMIZLE
  else if (strcmp(komutAdi, "TEMIZLE") == 0) {
    for (int i = 0; i < MAX_DOSYA; i++) {
      dosyaAdlari[i][0] = '\0';
      icerikOffset[i]   = 0;
      icerikUzunluk[i]  = 0;
    }
    memset(icerikHavuzu, 0, HAVUZ_BOYUTU);
    dosyaSayisi = 0;
    lcdSat0("Dosyalar silindi");
    logEkle("TEMIZLE", "ALL", true);
    ledBlink(5, 50); // tum dosyalar silindi
    eepromKaydet();
  }

  // SISTEM
  else if (strcmp(komutAdi, "SISTEM") == 0) {
    snprintf(gbuf, sizeof(gbuf), "Dosya:%d/5", dosyaSayisi);
    lcd.clear(); lcd.setCursor(0, 0); lcd.print(gbuf);
    snprintf(gbuf, sizeof(gbuf), "Bos:%dB EE:%s",
             (int)havuzBos(), kaliciDosyaSaklama ? "1" : "0");
    lcd.setCursor(0, 1); lcd.print(gbuf);
    if (debugMod) {
      Serial.print(F("Dosya:")); Serial.print(dosyaSayisi);
      Serial.print(F("/5 HavuzBos:")); Serial.print(havuzBos());
      Serial.print(F("B EE:")); Serial.println(kaliciDosyaSaklama ? F("ACIK") : F("KAPALI"));
    }
    logEkle("SISTEM", "", true);
  }

  // YARDIM
  else if (strcmp(komutAdi, "YARDIM") == 0) {
    lcdSat0("Komut:YARDIM");
    Serial.println(F("=== SoftArchX OS 2.0 ==="));
    Serial.println(F("-- Dosya --"));
    Serial.println(F("OLUSTUR <ad>              Yeni dosya (max 14 karakter)"));
    Serial.println(F("SIL <ad>                  Dosyayi sil"));
    Serial.println(F("DUZENLE <ad> <icerik>     Dosya duzenle"));
    Serial.println(F("GORUNTULE <ad>            Icerik goster"));
    Serial.println(F("LISTE                     Tum dosyalar"));
    Serial.println(F("ARA <kelime>              Iceriklerde ara"));
    Serial.println(F("BOYUT <ad>                Dosya boyutu"));
    Serial.println(F("TEMIZLE                   Tum dosyalari sil"));
    Serial.println(F("-- Sistem --"));
    Serial.println(F("SISTEM                    Sistem durumu"));
    Serial.println(F("DEBUG-MOD                 Debug ac/kapat"));
    Serial.println(F("LOG                       Son 3 islem (debug gerekli)"));
    Serial.println(F("YARDIM                    Bu menu"));
    Serial.println(F("-- EEPROM --"));
    Serial.println(F("AYARLAR -KaliciDosyaSaklama /on   Kalici depolama AC"));
    Serial.println(F("AYARLAR -KaliciDosyaSaklama /off  Kalici depolama KAPAT"));
    Serial.println(F("SIFIRLA                   Fabrika ayarlari + EEPROM temizle"));
    Serial.print(F("Havuz: ")); Serial.print(havuzBos());
    Serial.print(F("B bos / ")); Serial.print(HAVUZ_BOYUTU); Serial.println(F("B toplam"));
  }

  // DEBUG-MOD
  else if (strcmp(komutAdi, "DEBUG-MOD") == 0) {
    debugMod = !debugMod;
    lcdSat0(debugMod ? "Debug:ACIK" : "Debug:KAPALI");
  }

  // AYARLAR
  else if (strcmp(komutAdi, "AYARLAR") == 0) {
    if (strncmp(parametre, "-KaliciDosyaSaklama", 19) != 0) {
      lcdSat0("Ayar HATA"); logEkle("AYARLAR", "", false); return;
    }
    char *deger = parametre + 19;
    while (*deger == ' ') deger++;
    if (strcmp(deger, "/on") == 0) {
      kaliciDosyaSaklama = true;
      eepromKaydet();
      lcdIkiSatir("EEPROM:ACIK", "Kaydedildi");
      logEkle("AYARLAR", "EE/on", true);
      if (debugMod) Serial.println(F("Kalici depolama ACILDI."));
    } else if (strcmp(deger, "/off") == 0) {
      kaliciDosyaSaklama = false;
      eepromAyarKaydet();
      lcdIkiSatir("EEPROM:KAPALI", "Kalici kayit yok");
      logEkle("AYARLAR", "EE/off", true);
      if (debugMod) Serial.println(F("Kalici depolama KAPATILDI."));
    } else {
      lcdSat0("Ayar HATA"); logEkle("AYARLAR", "", false);
    }
  }

  // SIFIRLA
  else if (strcmp(komutAdi, "SIFIRLA") == 0) {
    lcd.clear(); lcd.print(F("Sifirlaniyor..."));
    progressBar(60);

    for (int i = 0; i < MAX_DOSYA; i++) {
      dosyaAdlari[i][0] = '\0';
      icerikOffset[i]   = 0;
      icerikUzunluk[i]  = 0;
    }
    memset(icerikHavuzu, 0, HAVUZ_BOYUTU);
    dosyaSayisi = 0; kaliciDosyaSaklama = false; debugMod = false;
    for (int i = 0; i < 3; i++) logKayitlari[i][0] = '\0';

    // EEPROM'u küçük parçalar halinde temizle (stack baskısı yok)
    int toplamByte = EEPROM_HAVUZ_START + HAVUZ_BOYUTU; // 698
    for (int i = 0; i < toplamByte; i++)
      EEPROM.update(i, 0xFF);

    ledBlink(5, 50); // sifirlama tamamlandi
    lcdIkiSatir("Sifirlama tamam", "EEPROM temizlendi");
    delay(2000);
    lcd.clear(); lcd.print(F("Sistem Hazir"));
  }

  // BILINMEYEN
  else {
    lcdSat0("Komut HATA");
    ledBlink(1, 500); // bilinmeyen komut hatasi
    logEkle(komutAdi, "", false);
  }
}
