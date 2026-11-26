// ============================================================
//  SoftArchX OS 3.2  -  Arduino Uno (ATmega328P)
//  16x2 LCD + seri komut arayuzu + EEPROM kalici depolama
//
//  v3.2: olcum, yazma onbellegi ve EEPROM korumasi
//   - watch: coklu / surekli olcum, min-max-ortalama ozeti, dosyaya kayit (-r: halka kayit)
//   - Yazma onbellegi (sysctl cache=1 | AYARLAR -OnBellek /on): degisiklikler RAM'de
//     toplanir; sync ile EEPROM'a yalniz NET FARK yazilir. Onbellek kapatilirken ve
//     umount'ta otomatik sync. OTO_SYNC_DK sonra da kendiliginden sync edilir.
//   - Degismeyen veriye ve commit hucrelerine hic yazilmaz; iki commit hucresi
//     dönüşümlü kullanilir (hucre basina yazim yariya iner)
//   - snprintf yerine kucuk bFmt (yaklasik 600 bayt Flash), kisaltilmis yardim
//
//  v3.1: Linux kabugu
//   - Linux komutlari: ls cat touch echo rm rmdir mkdir cd pwd mv cp stat
//     grep chmod df free uname uptime history clear ping set mount umount
//     sysctl mkfs fsck insmod rmmod lsmod tail help
//   - Eski komutlarin hepsi takma ad olarak AYNEN calisir (OLUSTUR, LISTE ...)
//   - Yol destegi: /a/b  ../x  .    Yonlendirme: >  >>    Tirnak: "iki kelime"
//   - Donanim modulleri /dev/ad altinda dosya gibi gorunur
//   - chmod -w ile salt okunur dosya (rm, echo, cat > ... engellenir)
//   - 'help' Linux komutlarini, 'help -eski' eski komutlari listeler
//   - EEPROM bicimi v3.0 ile ayni (mevcut veriler korunur)
//
//  EEPROM haritasi (MAX_KAYIT=8, MAX_DONANIM=4)
//    0         magic (0xAE)
//    1         ayarlar  bit0: kalici depolama  bit1: seri yanit  bit2: onbellek
//    2, 1023   commit   0xC3 = yazim tamam, 0x00 = yazim suruyor (iki hucre donusumlu)
//    3-4       tablo CRC16 (kayit + donanim tablolari)
//    5-188     kayit tablosu    8 x 23   (bayrak: b0 kullanimda, b1 klasor, b2 salt okunur)
//    189-236   donanim tablosu  4 x 12
//    237-836   icerik havuzu    600
// ============================================================

#include <Arduino.h>
#include <LiquidCrystal.h>
#include <EEPROM.h>
#include <Servo.h>
#include <stdarg.h>

// ---------- Ayarlanabilir sabitler ----------
#define LED_PIN        13      // yerlesik "L" LED'i
#define MAX_KAYIT      8       // dosya + klasor toplami (en fazla 16)
#define MAX_DONANIM    4
#define HAVUZ_BOYUTU   600     // tum dosya iceriklerinin ortak alani
#define KOMUT_BUF      128     // tek satir en fazla 127 karakter
#define LOG_SIZE       24
#define NAME_SIZE      15      // 14 karakter + null
#define DON_AD         9       // donanim adi en fazla 8 karakter
#define ARG_MAX        3       // bir komuttaki en fazla yol/arguman sayisi
#define KOK            0xFF    // kok klasor
#define DUZEN_ZAMAN    30000UL // satir modunda hareketsizlik zaman asimi
#define KAYAN_MS       700     // LCD kayan yazi hizi
#define OTO_SYNC_DK    10      // onbellekte bekleyen degisiklik en gec bu surede (dk) yazilir

// komut secenekleri (-r -f -y -l)
#define S_R 1
#define S_F 2
#define S_Y 4
#define S_L 8

// kayit bayraklari
#define B_KULLANIMDA 1
#define B_KLASOR     2
#define B_SALTOKUR   4

// ---------- EEPROM ----------
#define EE_MAGIC_DEGER  0xAE
#define EE_COMMIT_OK    0xC3
#define EE_MAGIC_ADDR   0
#define EE_AYAR_ADDR    1
#define EE_COMMIT_ADDR  2
#define EE_CRC_ADDR     3
#define EE_KAYIT_ADDR   5
#define EE_COMMIT2_ADDR 1023   // ikinci commit hucresi (yazim asinmasini paylasir)

struct __attribute__((packed)) Kayit {
  char     ad[NAME_SIZE];
  uint8_t  ust;      // ust klasor slotu, KOK = kok
  uint8_t  bayrak;
  uint16_t ofs;      // havuzdaki baslangic
  uint16_t uzn;      // icerik uzunlugu (null haric)
  uint16_t crc;      // icerik CRC16
};

struct __attribute__((packed)) Donanim {
  char    ad[DON_AD];
  uint8_t tur;
  uint8_t p1;
  uint8_t p2;
};

#define EE_DONANIM_ADDR (EE_KAYIT_ADDR + MAX_KAYIT * (int)sizeof(Kayit))
#define EE_HAVUZ_ADDR   (EE_DONANIM_ADDR + MAX_DONANIM * (int)sizeof(Donanim))

static_assert(sizeof(Kayit) == 23, "Kayit boyutu");
static_assert(sizeof(Donanim) == 12, "Donanim boyutu");
static_assert(MAX_KAYIT <= 16, "MAX_KAYIT en fazla 16");
static_assert(EE_HAVUZ_ADDR + HAVUZ_BOYUTU <= EE_COMMIT2_ADDR, "EEPROM tasiyor");

// ---------- Komut kimlikleri ve takma ad tablosu ----------
enum {
  C_OLUSTUR, C_TOUCH, C_MKDIR, C_SIL, C_RM, C_RMDIR, C_DUZENLE, C_EKLE, C_ECHO, C_CAT, C_GORUNTULE,
  C_LS, C_LISTE, C_ARA, C_GREP, C_STAT, C_TEMIZLE, C_CD, C_PWD, C_YENIAD, C_TASI, C_MV, C_CP, C_CHMOD,
  C_SISTEM, C_DF, C_FREE, C_UNAME, C_UPTIME, C_CLEAR, C_DEBUG, C_SET, C_LOG, C_HISTORY,
  C_AYARLAR, C_MOUNT, C_UMOUNT, C_SYSCTL, C_SIFIRLA, C_MKFS, C_FSCK,
  C_DONANIM, C_INSMOD, C_RMMOD, C_LSMOD, C_OKU, C_YAZ, C_IZLE, C_TAIL,
  C_HELP, C_YARDIM, C_PING, C_WATCH, C_SYNC
};
enum { D_YOK, D_MESAFE, D_SERVO, D_LED, D_BUTON, D_ANALOG, D_SAYI };
enum { EE_KAPALI, EE_OK, EE_YOK, EE_TABLO, EE_YARIM, EE_BOZUK };

// Tek listeden hem ad tablosu hem kimlik dizisi uretilir: ikisi hic kaymaz.
#define ALIAS_LISTE(X) \
  X("OLUSTUR", C_OLUSTUR) X("TOUCH", C_TOUCH) X("KLASOR", C_MKDIR) X("MKDIR", C_MKDIR) \
  X("SIL", C_SIL) X("RM", C_RM) X("RMDIR", C_RMDIR) X("DUZENLE", C_DUZENLE) X("EKLE", C_EKLE) \
  X("ECHO", C_ECHO) X("CAT", C_CAT) X("GORUNTULE", C_GORUNTULE) X("LS", C_LS) X("LISTE", C_LISTE) \
  X("ARA", C_ARA) X("GREP", C_GREP) X("STAT", C_STAT) X("BOYUT", C_STAT) X("TEMIZLE", C_TEMIZLE) \
  X("CD", C_CD) X("PWD", C_PWD) X("YOL", C_PWD) X("YENIAD", C_YENIAD) X("TASI", C_TASI) \
  X("MV", C_MV) X("CP", C_CP) X("KOPYALA", C_CP) X("CHMOD", C_CHMOD) \
  X("SISTEM", C_SISTEM) X("DF", C_DF) X("FREE", C_FREE) X("UNAME", C_UNAME) X("UPTIME", C_UPTIME) \
  X("CLEAR", C_CLEAR) X("DEBUG-MOD", C_DEBUG) X("SET", C_SET) X("LOG", C_LOG) X("HISTORY", C_HISTORY) \
  X("AYARLAR", C_AYARLAR) X("MOUNT", C_MOUNT) X("UMOUNT", C_UMOUNT) X("SYSCTL", C_SYSCTL) \
  X("SIFIRLA", C_SIFIRLA) X("MKFS", C_MKFS) X("DOGRULA", C_FSCK) X("FSCK", C_FSCK) \
  X("DONANIM", C_DONANIM) X("INSMOD", C_INSMOD) X("RMMOD", C_RMMOD) X("LSMOD", C_LSMOD) \
  X("OKU", C_OKU) X("YAZ", C_YAZ) X("IZLE", C_IZLE) X("TAIL", C_TAIL) \
  X("HELP", C_HELP) X("YARDIM", C_YARDIM) X("PING", C_PING) \
  X("WATCH", C_WATCH) X("SYNC", C_SYNC)
#define AD_STR(n, id) n "\0"
#define AD_IDX(n, id) id,
const char    AD_TABLO[] PROGMEM = ALIAS_LISTE(AD_STR);
const uint8_t AD_ID[]    PROGMEM = { ALIAS_LISTE(AD_IDX) };

const char DON_TURLERI[] PROGMEM = "MESAFE\0SERVO\0LED\0BUTON\0ANALOG";

// ---------- Global durum ----------
LiquidCrystal lcd(7, 6, 5, 4, 3, 2);
Servo    srv[MAX_DONANIM];
Kayit    kayit[MAX_KAYIT];
Donanim  don[MAX_DONANIM];
char     havuz[HAVUZ_BOYUTU];
char     bosStr[1] = {0};
uint8_t  curDir    = KOK;
bool     debugMod  = false;
bool     kalici    = false;
bool     seriYanit = false;
uint8_t  eeDurum   = EE_KAPALI;
uint8_t  eeAtilan  = 0;
bool     onbellek  = false;     // yazma onbellegi: degisiklikler sync'e kadar RAM'de kalir
bool     kirli     = false;     // EEPROM'a yazilmamis degisiklik var
unsigned long kirliZ = 0;       // ilk bekleyen degisikligin zamani
uint16_t eeYazilan = 0;         // son yazimda gercekten degisen bayt sayisi
uint8_t  commitSira = 0;        // hangi commit hucresi siradaki

char     komutTampon[KOMUT_BUF];
uint8_t  komutUzunluk = 0;
bool     satirTasti   = false;
char     logK[3][LOG_SIZE];
char     gbuf[18];

char    *arg[ARG_MAX];          // argCoz() sonucu: yol / kelime argumanlari
uint8_t  argN     = 0;
uint8_t  secenek  = 0;          // argCoz() sonucu: S_R | S_F | S_Y | S_L

int8_t        duzenIdx     = -1;
bool          duzenTemiz   = false;
bool          duzenDegisti = false;
unsigned long sonGirdi     = 0;

int8_t        kayanIdx = -1;
uint16_t      kayanPos = 0;
unsigned long kayanZ   = 0;

// ============================================================
//  GENEL YARDIMCILAR
// ============================================================

bool seriAcik() { return debugMod || seriYanit; }

int bosRam() {
#ifdef __AVR__
  extern int __heap_start, *__brkval;
  int v;
  return (int)&v - (__brkval == 0 ? (int)&__heap_start : (int)__brkval);
#else
  return 999;
#endif
}

// snprintf_P yerine: yalniz %u %d (16 bit), %s, %.Ns ve %% destekler.
// avr-libc vfprintf'ten cok kucuk. cap: tampon boyutu (null dahil).
void bFmt(char *o, uint8_t cap, PGM_P f, ...) {
  va_list ap;
  va_start(ap, f);
  uint8_t n = 0;
  char c;
  while (n + 1 < cap && (c = pgm_read_byte(f++))) {
    if (c != '%') { o[n++] = c; continue; }
    c = pgm_read_byte(f++);
    uint8_t pre = 255;
    if (c == '.') {
      pre = 0;
      while ((c = pgm_read_byte(f++)) >= '0' && c <= '9') pre = pre * 10 + (c - '0');
    }
    if (c == 's') {
      const char *t = va_arg(ap, const char*);
      while (*t && pre != 0 && n + 1 < cap) { o[n++] = *t++; if (pre != 255) pre--; }
    } else if (c == 'u' || c == 'd') {
      uint16_t v;
      if (c == 'd') {
        int sv = va_arg(ap, int);
        if (sv < 0) { if (n + 1 < cap) o[n++] = '-'; v = (uint16_t)(-sv); } else v = sv;
      } else v = va_arg(ap, unsigned int);
      char t[5];
      uint8_t k = 0;
      do { t[k++] = '0' + (v % 10); v /= 10; } while (v);
      while (k && n + 1 < cap) o[n++] = t[--k];
    } else if (c == '%') o[n++] = '%';
    else if (!c) break;
  }
  o[n] = 0;
  va_end(ap);
}

void ledBlink(uint8_t adet, uint16_t sure) {
  for (uint8_t i = 0; i < adet; i++) {
    digitalWrite(LED_PIN, HIGH); delay(sure);
    digitalWrite(LED_PIN, LOW);
    if (i < adet - 1) delay(sure);
  }
}

// Sik kullanilan LED desenleri (cagri yeri basina Flash tasarrufu)
__attribute__((noinline)) void ledOkuma() { ledBlink(1, 80); }
__attribute__((noinline)) void ledYazma() { ledBlink(2, 80); }
__attribute__((noinline)) void ledSilme() { ledBlink(3, 60); }
__attribute__((noinline)) void ledToplu() { ledBlink(5, 50); }

void bildirIc(const __FlashStringHelper *m, bool ok, bool zorunlu) {
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(m);
  if (debugMod) { lcd.setCursor(15, 0); lcd.print('D'); }
  if (zorunlu || seriAcik()) { Serial.print(ok ? F("OK ") : F("HATA ")); Serial.println(m); }
  if (!ok) ledBlink(1, 500);
}
void bildir(const __FlashStringHelper *m, bool ok)  { bildirIc(m, ok, false); }
void bildirZ(const __FlashStringHelper *m, bool ok) { bildirIc(m, ok, true); }

// Tekrarlanan hata mesajlari: Flash'ta bir kez saklanir
enum { H_KULLANIM_HATA, H_HAVUZ_DOLU, H_YOL_YOK, H_BULUNAMADI, H_DONANIM_YOK, H_ZATEN_VAR, H_AYGIT_YOK, H_SALT_OKUNUR, H_SECENEK_HATA, H_HEDEF_YOK, H_GECERSIZ_AD, H_KLASOR_YOK, H_AYAR_HATA, H_PIN_GECERSIZ };
const char HATA_MSG[] PROGMEM =
  "Kullanim HATA\0"
  "Havuz dolu\0"
  "Yol yok\0"
  "Bulunamadi\0"
  "Donanim yok\0"
  "Zaten var\0"
  "Aygit yok\0"
  "Salt okunur\0"
  "Secenek HATA\0"
  "Hedef yok\0"
  "Gecersiz ad\0"
  "Klasor yok\0"
  "Ayar HATA\0"
  "Pin gecersiz\0";
void hata(uint8_t id) {
  PGM_P p = HATA_MSG;
  while (id--) p += strlen_P(p) + 1;
  bildir((const __FlashStringHelper*)p, false);
}

void bildirR(const char *m, bool ok) {
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(m);
  if (debugMod) { lcd.setCursor(15, 0); lcd.print('D'); }
  if (seriAcik()) { Serial.print(ok ? F("OK ") : F("HATA ")); Serial.println(m); }
  if (!ok) ledBlink(1, 500);
}

void lcdIkiFF(const __FlashStringHelper *a, const __FlashStringHelper *b) {
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(a); lcd.setCursor(0, 1); lcd.print(b);
}
void lcdIkiFR(const __FlashStringHelper *a, const char *b) {
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(a); lcd.setCursor(0, 1); lcd.print(b);
}
void lcdIkiR(const char *a, const char *b) {
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(a); lcd.setCursor(0, 1); lcd.print(b);
}

void progressBar(uint16_t ms) {
  for (uint8_t i = 0; i <= 16; i++) {
    for (uint8_t j = 0; j < 16; j++) gbuf[j] = (j < i) ? '#' : '-';
    gbuf[16] = 0;
    lcd.setCursor(0, 1); lcd.print(gbuf);
    delay(ms);
  }
}

// Son 3 islem logu: "komut hedef ->1"
void logEkle(const char *komut, const char *hedef, bool ok) {
  memmove(logK[0], logK[1], LOG_SIZE);
  memmove(logK[1], logK[2], LOG_SIZE);
  char *p = logK[2];
  strncpy(p, komut, LOG_SIZE - 1); p[LOG_SIZE - 1] = 0;
  uint8_t n = strlen(p);
  if (hedef && hedef[0] && n < LOG_SIZE - 6) {
    p[n++] = ' ';
    while (*hedef && n < LOG_SIZE - 5) p[n++] = *hedef++;
    p[n] = 0;
  }
  if (n + 4 < LOG_SIZE) { p[n++] = ' '; p[n++] = '-'; p[n++] = '>'; p[n++] = ok ? '1' : '0'; p[n] = 0; }
}

// Bosluklarla ayrilmis siradaki kelimeyi dondurur ("cift tirnak" icindeki bosluklar korunur)
char* kelime(char **pp) {
  char *s = *pp;
  while (*s == ' ') s++;
  char kapat = ' ';
  if (*s == '"') { kapat = '"'; s++; }
  char *b = s;
  while (*s && *s != kapat) s++;
  if (*s) *s++ = 0;
  *pp = s;
  return b;
}
char* bosluksuz(char *p) { while (*p == ' ') p++; return p; }

void strUpper(char *s) {
  for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32;
}

// Satirdaki kelimeleri arg[] dizisine, -r -f -y -l harflerini secenek'e ayirir.
// Tanimsiz harf veya fazla arguman varsa false.
bool argCoz(char *p) {
  argN = 0; secenek = 0;
  for (;;) {
    char *t = kelime(&p);
    if (!*t) return true;
    if (t[0] == '-' && t[1]) {
      for (char *c = t + 1; *c; c++) {
        if (*c == 'r' || *c == 'R') secenek |= S_R;
        else if (*c == 'f') secenek |= S_F;
        else if (*c == 'y') secenek |= S_Y;
        else if (*c == 'l') secenek |= S_L;
        else return false;
      }
    } else if (argN < ARG_MAX) arg[argN++] = t;
    else return false;
  }
}

// Tirnak disindaki ilk '>' veya '>>' isaretinde satiri keser; hedef yolu dondurur
// (yonlendirme yoksa NULL). *ekle: '>>' ise true.
char* yonlendir(char *s, bool *ekle) {
  char *bas = s;
  bool tirnak = false;
  *ekle = false;
  for (; *s; s++) {
    if (*s == '"') tirnak = !tirnak;
    else if (*s == '>' && !tirnak) {
      *ekle = (s[1] == '>');
      char *h = s + (*ekle ? 2 : 1);
      char *t = s;
      while (t > bas && t[-1] == ' ') t--;
      *t = 0;
      return bosluksuz(h);
    }
  }
  return NULL;
}

// "metin" -> metin ve \n -> satir sonu
char* metinHazirla(char *t) {
  t = bosluksuz(t);
  uint8_t n = strlen(t);
  if (n >= 2 && t[0] == '"' && t[n - 1] == '"') { t[n - 1] = 0; t++; }
  char *r = t, *w = t;
  while (*r) {
    if (r[0] == '\\' && r[1] == 'n') { *w++ = '\n'; r += 2; }
    else *w++ = *r++;
  }
  *w = 0;
  return t;
}

// ---------- CRC16-CCITT ----------
uint16_t crcBayt(uint16_t c, uint8_t b) {
  c ^= (uint16_t)b << 8;
  for (uint8_t i = 0; i < 8; i++)
    c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
  return c;
}
uint16_t crc16(const uint8_t *d, uint16_t n, uint16_t c) {
  while (n--) c = crcBayt(c, *d++);
  return c;
}
uint16_t crc16Ee(int addr, uint16_t n, uint16_t c) {
  while (n--) c = crcBayt(c, EEPROM.read(addr++));
  return c;
}

// ============================================================
//  KAYIT TABLOSU (dosya + klasor) VE YOL COZUMLEME
// ============================================================

bool kUsed(uint8_t i)   { return kayit[i].bayrak & B_KULLANIMDA; }
bool kFolder(uint8_t i) { return (kayit[i].bayrak & (B_KULLANIMDA | B_KLASOR)) == (B_KULLANIMDA | B_KLASOR); }
bool kFile(uint8_t i)   { return (kayit[i].bayrak & (B_KULLANIMDA | B_KLASOR)) == B_KULLANIMDA; }
bool yazilabilir(uint8_t i) { return !(kayit[i].bayrak & B_SALTOKUR); }
// Silinen kaydin hicbir izi kalmasin: tablo "net fark" karsilastirmasi icin tekdüze olmali
void kayitBosalt(uint8_t i) { memset(&kayit[i], 0, sizeof(Kayit)); }

bool yazIzni(uint8_t i) {
  if (yazilabilir(i)) return true;
  hata(H_SALT_OKUNUR);
  return false;
}

int8_t kBul(const char *ad, uint8_t ust) {
  for (uint8_t i = 0; i < MAX_KAYIT; i++)
    if (kUsed(i) && kayit[i].ust == ust && strcmp(kayit[i].ad, ad) == 0) return i;
  return -1;
}
int8_t kBos() {
  for (uint8_t i = 0; i < MAX_KAYIT; i++) if (!kUsed(i)) return i;
  return -1;
}
uint8_t kSay() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < MAX_KAYIT; i++) if (kUsed(i)) n++;
  return n;
}
uint8_t kDosyaSay() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < MAX_KAYIT; i++) if (kFile(i)) n++;
  return n;
}
uint8_t kCocuk(uint8_t ust) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < MAX_KAYIT; i++) if (kUsed(i) && kayit[i].ust == ust) n++;
  return n;
}
uint8_t donSay() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < MAX_DONANIM; i++) if (don[i].tur) n++;
  return n;
}

bool adGecerli(const char *s) {
  uint8_t n = strlen(s);
  if (n == 0 || n >= NAME_SIZE) return false;
  if (strcmp_P(s, PSTR(".")) == 0 || strcmp_P(s, PSTR("..")) == 0) return false;
  for (uint8_t i = 0; i < n; i++)
    if (s[i] == '/' || s[i] == ' ' || s[i] == '>' || s[i] == '"') return false;
  return true;
}

bool adUygun(uint8_t ust, const char *ad) {
  if (!adGecerli(ad)) { hata(H_GECERSIZ_AD); return false; }
  if (ust == KOK && strcmp_P(ad, PSTR("dev")) == 0) { bildir(F("Ayrilmis ad"), false); return false; }
  return true;
}

// Yolun son bilesenini ayirir: ust klasoru *ust'a, son adi 'son'a (NAME_SIZE tampon) yazar.
// "/" ile baslayan yol kokten, digerleri bulunulan klasorden baslar. "." ve ".." desteklenir.
// Ara bilesen yoksa/klasor degilse veya bir ad cok uzunsa false.
bool yolCoz(const char *y, uint8_t *ust, char *son) {
  uint8_t d = (*y == '/') ? KOK : curDir;
  while (*y == '/') y++;
  for (;;) {
    uint8_t n = 0;
    while (*y && *y != '/') { if (n < NAME_SIZE - 1) son[n] = *y; n++; y++; }
    if (n >= NAME_SIZE) return false;
    son[n] = 0;
    while (*y == '/') y++;
    if (!*y) { *ust = d; return true; }
    if (strcmp_P(son, PSTR(".")) == 0) continue;
    if (strcmp_P(son, PSTR("..")) == 0) { if (d != KOK) d = kayit[d].ust; continue; }
    int8_t i = kBul(son, d);
    if (i < 0 || !kFolder(i)) return false;
    d = i;
  }
}

// Yolu bir dugume cozer: slot numarasi ya da KOK
bool yolDugum(const char *y, uint8_t *dugum) {
  uint8_t ust; char son[NAME_SIZE];
  if (!yolCoz(y, &ust, son)) return false;
  if (!son[0] || strcmp_P(son, PSTR(".")) == 0) { *dugum = ust; return true; }
  if (strcmp_P(son, PSTR("..")) == 0) { *dugum = (ust == KOK) ? KOK : kayit[ust].ust; return true; }
  int8_t i = kBul(son, ust);
  if (i < 0) return false;
  *dugum = i;
  return true;
}

// Var olan bir dosya/klasoru bulur. Yoksa mesaj verir, -1 doner.
int8_t yolKayit(const char *y) {
  uint8_t d;
  if (!yolDugum(y, &d) || d == KOK) { hata(H_BULUNAMADI); return -1; }
  return d;
}
int8_t yolDosya(const char *y) {
  int8_t i = yolKayit(y);
  if (i < 0) return -1;
  if (!kFile(i)) { bildir(F("Dosya degil"), false); return -1; }
  return i;
}

// /dev/ad -> "ad", baska yol -> NULL
const char* devAd(const char *y) { return strncmp_P(y, PSTR("/dev/"), 5) == 0 ? y + 5 : NULL; }

// Belirli klasorde yeni kayit acar. Zaten varsa: varsaTamam ve dosyaysa onu dondurur.
int8_t yaratIn(uint8_t ust, const char *ad, bool klasor, bool varsaTamam, bool *yeni) {
  *yeni = false;
  int8_t var = kBul(ad, ust);
  if (var >= 0) {
    if (varsaTamam && !klasor && kFile(var)) return var;
    hata(H_ZATEN_VAR);
    return -1;
  }
  if (!adUygun(ust, ad)) return -1;
  int8_t s = kBos();
  if (s < 0) { bildir(F("Limit doldu"), false); return -1; }
  memset(&kayit[s], 0, sizeof(Kayit));
  strncpy(kayit[s].ad, ad, NAME_SIZE - 1);
  kayit[s].ust = ust;
  kayit[s].bayrak = klasor ? (B_KULLANIMDA | B_KLASOR) : B_KULLANIMDA;
  *yeni = true;
  return s;
}
int8_t yarat(const char *y, bool klasor, bool varsaTamam, bool *yeni) {
  uint8_t ust; char ad[NAME_SIZE];
  *yeni = false;
  if (!yolCoz(y, &ust, ad)) { hata(H_YOL_YOK); return -1; }
  return yaratIn(ust, ad, klasor, varsaTamam, yeni);
}

void yolYaz(uint8_t dugum, char *out, uint8_t cap) {
  uint8_t zincir[MAX_KAYIT];
  uint8_t n = 0, c = dugum;
  while (c != KOK && c < MAX_KAYIT && n < MAX_KAYIT) { zincir[n++] = c; c = kayit[c].ust; }
  uint8_t pos = 0;
  if (n == 0) { out[0] = '/'; out[1] = 0; return; }
  while (n--) {
    if (pos + 1 < cap) out[pos++] = '/';
    const char *ad = kayit[zincir[n]].ad;
    while (*ad && pos + 1 < cap) out[pos++] = *ad++;
  }
  out[pos] = 0;
}

// i, dugum klasorunun (rek ise torunlarinin da) icinde mi?
bool kapsam(uint8_t i, uint8_t dugum, bool rek) {
  uint8_t d = kayit[i].ust;
  for (uint8_t n = 0; n <= MAX_KAYIT; n++) {
    if (d == dugum) return true;
    if (!rek || d == KOK || d >= MAX_KAYIT) return false;
    d = kayit[d].ust;
  }
  return false;
}

// ============================================================
//  ICERIK HAVUZU
//  Havuz her islemden sonra "sikisik" tutulur: dosyalar [0, kullanilan)
//  araliginda ust uste durur. Icerigi bos dosya havuzda yer tutmaz.
// ============================================================

char* icerik(uint8_t i) {
  return (kayit[i].uzn > 0 && kayit[i].ofs < HAVUZ_BOYUTU) ? havuz + kayit[i].ofs : bosStr;
}

uint16_t havuzKullanilan() {
  uint16_t t = 0;
  for (uint8_t i = 0; i < MAX_KAYIT; i++)
    if (kFile(i) && kayit[i].uzn > 0) t += kayit[i].uzn + 1;
  return t;
}
uint16_t havuzBos() {
  uint16_t k = havuzKullanilan();
  return (k < HAVUZ_BOYUTU) ? HAVUZ_BOYUTU - k : 0;
}

// Dosyalari BASLANGIC OFSETI SIRASINA gore one kaydirir. (Slot sirasina gore
// kaydirmak, baska dosyanin verisinin ustune yazabilir.)
void havuzSikistir() {
  uint16_t yaz = 0, islendi = 0;
  for (;;) {
    int8_t en = -1; uint16_t enOfs = 0xFFFF;
    for (uint8_t i = 0; i < MAX_KAYIT; i++) {
      if (!kFile(i) || kayit[i].uzn == 0 || (islendi & (1u << i))) continue;
      if (kayit[i].ofs < enOfs) { enOfs = kayit[i].ofs; en = i; }
    }
    if (en < 0) break;
    islendi |= (1u << en);
    uint16_t n = kayit[en].uzn + 1;
    if (kayit[en].ofs != yaz) memmove(havuz + yaz, havuz + kayit[en].ofs, n);
    kayit[en].ofs = yaz;
    yaz += n;
  }
}

void tersle(uint16_t a, uint16_t b) {   // havuz[a..b) ters cevir
  while (a + 1 < b) { b--; char t = havuz[a]; havuz[a] = havuz[b]; havuz[b] = t; a++; }
}

// Dosya icerigini havuzun sonuna alir (ek bellek gerektirmeden dondurme)
void sonaTasi(uint8_t i) {
  uint16_t kull = havuzKullanilan();
  uint16_t n = kayit[i].uzn + 1, o = kayit[i].ofs;
  if (o + n >= kull) return;
  tersle(o, o + n); tersle(o + n, kull); tersle(o, kull);
  for (uint8_t j = 0; j < MAX_KAYIT; j++)
    if (j != i && kFile(j) && kayit[j].uzn > 0 && kayit[j].ofs > o) kayit[j].ofs -= n;
  kayit[i].ofs = kull - n;
}

void kCrcGuncelle(uint8_t i) {
  kayit[i].crc = kayit[i].uzn ? crc16((const uint8_t*)havuz + kayit[i].ofs, kayit[i].uzn, 0xFFFF) : 0;
}

void icerikSil(uint8_t i) {
  kayit[i].uzn = 0; kayit[i].ofs = 0; kayit[i].crc = 0;
  havuzSikistir();
}

// Sona ekler (satirAyir: mevcut icerik varsa once '\n'). Sigmazsa HIC degistirmez.
// kaynak >= 0 ise eklenecek metin o dosyanin icerigidir: havuz icinde oldugundan
// dosya tasinsa bile slot uzerinden yeniden okunur.
bool icerikEkleCekirdek(uint8_t i, const char *m, int8_t kaynak, bool satirAyir) {
  uint16_t len = (kaynak >= 0) ? kayit[kaynak].uzn : strlen(m);
  uint16_t ek = len + ((satirAyir && kayit[i].uzn > 0) ? 1 : 0);
  if (ek == 0) return true;
  uint16_t gerek = (kayit[i].uzn == 0) ? ek + 1 : ek;
  if (gerek > havuzBos()) return false;
  havuzSikistir();
  if (kayit[i].uzn == 0) kayit[i].ofs = havuzKullanilan(); else sonaTasi(i);
  if (kaynak >= 0) m = havuz + kayit[kaynak].ofs;
  char *h = havuz + kayit[i].ofs + kayit[i].uzn;
  if (satirAyir && kayit[i].uzn > 0) *h++ = '\n';
  memcpy(h, m, len); h += len; *h = 0;
  kayit[i].uzn += ek;
  kCrcGuncelle(i);
  return true;
}
bool icerikEkle(uint8_t i, const char *m, bool satirAyir) { return icerikEkleCekirdek(i, m, -1, satirAyir); }
bool icerikEkleDosya(uint8_t i, uint8_t k, bool satirAyir) { return icerikEkleCekirdek(i, NULL, k, satirAyir); }

// Eski icerik yerine yenisini koyar. Yeni icerik sigmiyorsa eskisi KORUNUR.
bool icerikDegistir(uint8_t i, const char *m) {
  uint16_t len = strlen(m);
  uint16_t eski = kayit[i].uzn ? kayit[i].uzn + 1 : 0;
  uint16_t yeni = len ? len + 1 : 0;
  if (yeni > havuzBos() + eski) return false;
  icerikSil(i);
  return icerikEkle(i, m, false);
}
bool icerikDegistirDosya(uint8_t i, uint8_t k) {
  uint16_t len = kayit[k].uzn;
  uint16_t eski = kayit[i].uzn ? kayit[i].uzn + 1 : 0;
  uint16_t yeni = len ? len + 1 : 0;
  if (yeni > havuzBos() + eski) return false;
  icerikSil(i);
  return icerikEkleDosya(i, k, false);
}

// ============================================================
//  EEPROM (CRC16 + commit bayragi)
//  Yazim sirasi: commit=0 -> havuz -> tablolar -> tablo CRC -> commit=OK
//  Yazim yarida kesilirse commit!=OK kalir; acilista dosya CRC'leri tek tek
//  dogrulanir, saglam olanlar kurtarilir, bozuklar atilir.
// ============================================================

// EEPROM hucresini yalniz DEGISIYORSA yazar ve yazilan bayti sayar
void eeU(int addr, uint8_t v) {
  if (EEPROM.read(addr) != v) { EEPROM.write(addr, v); eeYazilan++; }
}
uint8_t ayarBayti() { return (kalici ? 1 : 0) | (seriYanit ? 2 : 0) | (onbellek ? 4 : 0); }

void eepromAyarKaydet() {
  eeU(EE_MAGIC_ADDR, EE_MAGIC_DEGER);
  eeU(EE_AYAR_ADDR, ayarBayti());
}

void eepromBlokYaz(int addr, const uint8_t *d, uint16_t n) {
  for (uint16_t i = 0; i < n; i++) eeU(addr + i, d[i]);
}
void eepromBlokOku(int addr, uint8_t *d, uint16_t n) {
  for (uint16_t i = 0; i < n; i++) d[i] = EEPROM.read(addr + i);
}

// 0: hic yazilmamis   1: tamam   2: yazim yarida kalmis
uint8_t eeCommitDurum() {
  uint8_t a = EEPROM.read(EE_COMMIT_ADDR), b = EEPROM.read(EE_COMMIT2_ADDR);
  if (a == 0x00 || b == 0x00) return 2;
  if (a == EE_COMMIT_OK && (b == EE_COMMIT_OK || b == 0xFF)) return 1;   // 0xFF: eski bicim
  return 0;
}

// RAM'deki durum EEPROM'dakinden farkli mi? (karsilastirma: hicbir sey yazmaz)
bool eeFark(uint16_t kull, uint16_t crc) {
  if (EEPROM.read(EE_MAGIC_ADDR) != EE_MAGIC_DEGER || eeCommitDurum() != 1) return true;
  if (EEPROM.read(EE_AYAR_ADDR) != ayarBayti()) return true;
  if ((((uint16_t)EEPROM.read(EE_CRC_ADDR) << 8) | EEPROM.read(EE_CRC_ADDR + 1)) != crc) return true;
  const uint8_t *t = (const uint8_t*)kayit;
  for (uint16_t i = 0; i < sizeof(kayit); i++) if (EEPROM.read(EE_KAYIT_ADDR + i) != t[i]) return true;
  t = (const uint8_t*)don;
  for (uint16_t i = 0; i < sizeof(don); i++) if (EEPROM.read(EE_DONANIM_ADDR + i) != t[i]) return true;
  for (uint16_t i = 0; i < kull; i++) if (EEPROM.read(EE_HAVUZ_ADDR + i) != (uint8_t)havuz[i]) return true;
  return false;
}

// RAM'deki durumu EEPROM'a yazar (yalniz farklar). Fark yoksa commit hucrelerine bile dokunmaz.
// Sira: commit=0 -> havuz -> tablolar -> tablo CRC -> commit=OK
void eepromYaz() {
  if (!kalici) return;
  havuzSikistir();
  uint16_t kull = havuzKullanilan();
  uint16_t c = crc16((const uint8_t*)kayit, sizeof(kayit), 0xFFFF);
  c = crc16((const uint8_t*)don, sizeof(don), c);
  kirli = false;
  eeYazilan = 0;
  if (!eeFark(kull, c)) return;
  digitalWrite(LED_PIN, HIGH);                  // yazarken LED sabit: gucu kesmeyin
  eeU((commitSira++ & 1) ? EE_COMMIT2_ADDR : EE_COMMIT_ADDR, 0x00);
  eepromAyarKaydet();
  eepromBlokYaz(EE_HAVUZ_ADDR, (const uint8_t*)havuz, kull);
  eepromBlokYaz(EE_KAYIT_ADDR, (const uint8_t*)kayit, sizeof(kayit));
  eepromBlokYaz(EE_DONANIM_ADDR, (const uint8_t*)don, sizeof(don));
  eeU(EE_CRC_ADDR, c >> 8);
  eeU(EE_CRC_ADDR + 1, c & 0xFF);
  eeU(EE_COMMIT_ADDR, EE_COMMIT_OK);
  eeU(EE_COMMIT2_ADDR, EE_COMMIT_OK);
  digitalWrite(LED_PIN, LOW);
  eeDurum = EE_OK; eeAtilan = 0;
}

void kirliIsaretle() {
  if (!kirli) { kirli = true; kirliZ = millis(); }
}

// Her veri degisikliginden sonra cagrilir: onbellek aciksa yalniz isaretler, kapaliysa hemen yazar
void eepromKaydet() {
  if (!kalici) return;
  if (onbellek) kirliIsaretle(); else eepromYaz();
}

// Bekleyen degisiklik OTO_SYNC_DK dakikayi asarsa, seri hat sessizken yazar
void otoSync() {
  if (!kirli || !kalici || duzenIdx >= 0) return;
  if (millis() - kirliZ < (unsigned long)OTO_SYNC_DK * 60000UL) return;
  if (Serial.available() || millis() - sonGirdi < 2000) return;
  eepromYaz();
}

bool pinIzinli(uint8_t p) { return (p >= 8 && p <= 12) || (p >= 14 && p <= 19); }
void donBaslat(uint8_t i);

// RAM bos olmali. EEPROM'daki goruntuyu dogrulayip RAM'e yukler.
uint8_t eepromVeriYukle() {
  if (EEPROM.read(EE_MAGIC_ADDR) != EE_MAGIC_DEGER) return EE_YOK;
  uint8_t commit = eeCommitDurum();
  if (commit == 0) return EE_YOK;                    // hic yazilmamis

  eepromBlokOku(EE_KAYIT_ADDR, (uint8_t*)kayit, sizeof(kayit));
  eepromBlokOku(EE_DONANIM_ADDR, (uint8_t*)don, sizeof(don));
  uint16_t beklenen = ((uint16_t)EEPROM.read(EE_CRC_ADDR) << 8) | EEPROM.read(EE_CRC_ADDR + 1);
  if (crc16Ee(EE_KAYIT_ADDR, EE_HAVUZ_ADDR - EE_KAYIT_ADDR, 0xFFFF) != beklenen) {
    memset(kayit, 0, sizeof(kayit)); memset(don, 0, sizeof(don));
    return EE_TABLO;
  }
  uint8_t atilan = 0;
  for (uint8_t i = 0; i < MAX_KAYIT; i++) {
    if (!kUsed(i)) { kayitBosalt(i); continue; }
    kayit[i].ad[NAME_SIZE - 1] = 0;
    if (kFolder(i)) { kayit[i].ofs = 0; kayit[i].uzn = 0; kayit[i].crc = 0; continue; }
    if (kayit[i].uzn == 0) { kayit[i].ofs = 0; continue; }
    if ((uint32_t)kayit[i].ofs + kayit[i].uzn + 1 > HAVUZ_BOYUTU ||
        crc16Ee(EE_HAVUZ_ADDR + kayit[i].ofs, kayit[i].uzn, 0xFFFF) != kayit[i].crc) {
      kayitBosalt(i); atilan++; continue;       // bozuk dosya: dislanir
    }
    eepromBlokOku(EE_HAVUZ_ADDR + kayit[i].ofs, (uint8_t*)havuz + kayit[i].ofs, kayit[i].uzn);
    havuz[kayit[i].ofs + kayit[i].uzn] = 0;
  }
  for (uint8_t i = 0; i < MAX_KAYIT; i++)            // ust klasoru olmayan kaydi koke al
    if (kUsed(i) && kayit[i].ust != KOK && (kayit[i].ust >= MAX_KAYIT || !kFolder(kayit[i].ust))) kayit[i].ust = KOK;
  for (uint8_t i = 0; i < MAX_DONANIM; i++) {
    don[i].ad[DON_AD - 1] = 0;
    bool gecerli = don[i].tur > D_YOK && don[i].tur < D_SAYI && pinIzinli(don[i].p1) &&
                   (don[i].tur != D_MESAFE || pinIzinli(don[i].p2));
    if (!gecerli) memset(&don[i], 0, sizeof(Donanim)); else donBaslat(i);
  }
  havuzSikistir();
  eeAtilan = atilan;
  if (commit != 1) return EE_YARIM;
  return atilan ? EE_BOZUK : EE_OK;
}

void eepromYukle() {
  if (EEPROM.read(EE_MAGIC_ADDR) != EE_MAGIC_DEGER) return;
  uint8_t a = EEPROM.read(EE_AYAR_ADDR);
  kalici = a & 1; seriYanit = a & 2; onbellek = a & 4;
  if (kalici) eeDurum = eepromVeriYukle();
}

// EEPROM'daki goruntuyu (RAM'den bagimsiz) dogrular
uint8_t eepromDogrula(uint8_t *toplam, uint8_t *bozuk) {
  if (!kalici) return EE_KAPALI;
  if (EEPROM.read(EE_MAGIC_ADDR) != EE_MAGIC_DEGER) return EE_YOK;
  uint16_t beklenen = ((uint16_t)EEPROM.read(EE_CRC_ADDR) << 8) | EEPROM.read(EE_CRC_ADDR + 1);
  if (crc16Ee(EE_KAYIT_ADDR, EE_HAVUZ_ADDR - EE_KAYIT_ADDR, 0xFFFF) != beklenen) return EE_TABLO;
  Kayit k;
  for (uint8_t i = 0; i < MAX_KAYIT; i++) {
    EEPROM.get(EE_KAYIT_ADDR + i * (int)sizeof(Kayit), k);
    if ((k.bayrak & (B_KULLANIMDA | B_KLASOR)) != B_KULLANIMDA || k.uzn == 0) continue;
    (*toplam)++;
    if ((uint32_t)k.ofs + k.uzn + 1 > HAVUZ_BOYUTU ||
        crc16Ee(EE_HAVUZ_ADDR + k.ofs, k.uzn, 0xFFFF) != k.crc) (*bozuk)++;
  }
  if (eeCommitDurum() != 1) return EE_YARIM;
  return *bozuk ? EE_BOZUK : EE_OK;
}

// ============================================================
//  DONANIM MODULLERI
//  Kullanilabilir pinler: 8-12 ve A0-A5 (2-7 LCD, 13 durum LED'i)
// ============================================================

uint8_t pinCoz(const char *s) {
  if ((s[0] == 'A' || s[0] == 'a') && s[1] >= '0' && s[1] <= '5' && !s[2]) return 14 + (s[1] - '0');
  if (!*s) return 255;
  uint16_t n = 0;
  for (; *s; s++) {
    if (*s < '0' || *s > '9') return 255;
    n = n * 10 + (*s - '0');
    if (n > 40) return 255;
  }
  return pinIzinli(n) ? n : 255;
}

void pinMetin(char *out, uint8_t p) {
  if (p >= 14) { out[0] = 'A'; out[1] = '0' + (p - 14); out[2] = 0; }
  else bFmt(out, 4, PSTR("%u"), p);
}

bool pinKullanimda(uint8_t p) {
  for (uint8_t i = 0; i < MAX_DONANIM; i++)
    if (don[i].tur && (don[i].p1 == p || (don[i].tur == D_MESAFE && don[i].p2 == p))) return true;
  return false;
}
int8_t donBul(const char *ad) {
  for (uint8_t i = 0; i < MAX_DONANIM; i++)
    if (don[i].tur && strcmp(don[i].ad, ad) == 0) return i;
  return -1;
}
int8_t donBos() {
  for (uint8_t i = 0; i < MAX_DONANIM; i++) if (!don[i].tur) return i;
  return -1;
}
int8_t turBul(const char *ad) {
  PGM_P p = DON_TURLERI;
  for (int8_t i = 1; i < D_SAYI; i++) {
    if (strcmp_P(ad, p) == 0) return i;
    p += strlen_P(p) + 1;
  }
  return 0;
}
PGM_P turPtr(uint8_t t) {
  PGM_P p = DON_TURLERI;
  for (uint8_t i = 1; i < t; i++) p += strlen_P(p) + 1;
  return p;
}

void donBaslat(uint8_t i) {
  switch (don[i].tur) {
    case D_MESAFE: pinMode(don[i].p1, OUTPUT); pinMode(don[i].p2, INPUT); digitalWrite(don[i].p1, LOW); break;
    case D_SERVO:  srv[i].attach(don[i].p1); break;
    case D_LED:    pinMode(don[i].p1, OUTPUT); digitalWrite(don[i].p1, LOW); break;
    case D_BUTON:  pinMode(don[i].p1, INPUT_PULLUP); break;
    case D_ANALOG: pinMode(don[i].p1, INPUT); break;
  }
}
void donDurdur(uint8_t i) {
  if (!don[i].tur) return;
  if (don[i].tur == D_SERVO) srv[i].detach();
  pinMode(don[i].p1, INPUT);
  if (don[i].tur == D_MESAFE) pinMode(don[i].p2, INPUT);
  memset(&don[i], 0, sizeof(Donanim));
}

int16_t donOku(uint8_t i) {
  uint8_t p1 = don[i].p1;
  switch (don[i].tur) {
    case D_MESAFE: {
      digitalWrite(p1, LOW); delayMicroseconds(2);
      digitalWrite(p1, HIGH); delayMicroseconds(10); digitalWrite(p1, LOW);
      unsigned long d = pulseIn(don[i].p2, HIGH, 30000UL);   // ~5 m
      return d ? (int16_t)(d / 58) : -1;
    }
    case D_SERVO:  return srv[i].read();
    case D_LED:    return digitalRead(p1);
    case D_BUTON:  return digitalRead(p1) == LOW ? 1 : 0;
    case D_ANALOG: return analogRead(p1);
  }
  return -1;
}

void degerMetin(uint8_t i, int16_t v) {      // sonucu gbuf'a yazar
  if (don[i].tur == D_MESAFE) {
    if (v < 0) strcpy_P(gbuf, PSTR("Menzil disi"));
    else bFmt(gbuf, sizeof(gbuf), PSTR("%d cm"), v);
  } else if (don[i].tur == D_SERVO) bFmt(gbuf, sizeof(gbuf), PSTR("%d derece"), v);
  else bFmt(gbuf, sizeof(gbuf), PSTR("%d"), v);
}

// Aygita deger yazar (servo: aci 0-180, led: 0/1)
bool donYazDeger(uint8_t i, const char *dg) {
  if (!*dg || (dg[0] != '-' && (dg[0] < '0' || dg[0] > '9'))) { bildir(F("Deger HATA"), false); return false; }
  int v = atoi(dg);
  if (don[i].tur == D_SERVO) {
    if (v < 0 || v > 180) { bildir(F("Aci 0-180"), false); return false; }
    srv[i].write(v);
  } else if (don[i].tur == D_LED) {
    digitalWrite(don[i].p1, v ? HIGH : LOW);
  } else { bildir(F("Yazilamaz"), false); return false; }
  bFmt(gbuf, sizeof(gbuf), PSTR("%.8s=%d"), don[i].ad, v);
  bildirR(gbuf, true);
  ledOkuma();
  return true;
}

// Aygiti okur; f >= 0 ise "ad=deger" satirini dosyaya yazar (ekle: sona, degilse yerine)
bool okuCekirdek(uint8_t i, int8_t f, bool ekle) {
  int16_t v = donOku(i);
  degerMetin(i, v);
  lcdIkiR(don[i].ad, gbuf);
  if (seriAcik()) { Serial.print(don[i].ad); Serial.print('='); Serial.println(gbuf); }
  if (f >= 0) {
    char satir[20];
    bFmt(satir, sizeof(satir), PSTR("%s=%d"), don[i].ad, v);
    bool ok = ekle ? icerikEkle(f, satir, true) : icerikDegistir(f, satir);
    if (!ok) { hata(H_HAVUZ_DOLU); return false; }
    eepromKaydet();
  }
  ledOkuma();
  return true;
}

// Surekli okur; seri porta herhangi bir sey gelince veya 2 dk sonra biter
bool izleCekirdek(uint8_t i) {
  unsigned long bas = millis();
  while (!Serial.available() && millis() - bas < 120000UL) {
    int16_t v = donOku(i);
    degerMetin(i, v);
    lcd.clear(); lcd.setCursor(0, 0); lcd.print(don[i].ad); lcd.print(F(" (izle)"));
    lcd.setCursor(0, 1); lcd.print(gbuf);
    if (seriAcik()) { Serial.print(don[i].ad); Serial.print('='); Serial.println(gbuf); }
    delay(250);
  }
  while (Serial.available()) Serial.read();
  bildir(F("Izleme bitti"), true);
  return true;
}

// ============================================================
//  LCD KAYAN YAZI (bloklamaz) ve SATIR MODU EDITOR
// ============================================================

void pencereYaz(uint8_t i, uint16_t pos) {
  const char *ic = icerik(i);
  uint16_t n = kayit[i].uzn;
  for (uint8_t k = 0; k < 16; k++) {
    char c = (pos + k < n) ? ic[pos + k] : ' ';
    gbuf[k] = (c == '\n') ? ' ' : c;
  }
  gbuf[16] = 0;
  lcd.setCursor(0, 1); lcd.print(gbuf);
}

void kayanBaslat(uint8_t i) {
  kayanIdx = i; kayanPos = 0; kayanZ = millis();
  pencereYaz(i, 0);
}

void kayanGuncelle() {
  if (kayanIdx < 0 || millis() - kayanZ < KAYAN_MS) return;
  kayanZ = millis();
  uint8_t i = kayanIdx;
  if (!kUsed(i) || kayit[i].uzn <= 16 || kayanPos + 16 >= kayit[i].uzn) { kayanIdx = -1; return; }
  kayanPos++;
  pencereYaz(i, kayanPos);
}

void duzenBaslat(uint8_t i, bool temiz) {
  duzenIdx = i; duzenTemiz = temiz; duzenDegisti = false; sonGirdi = millis();
  bFmt(gbuf, sizeof(gbuf), PSTR("Duzen:%.10s"), kayit[i].ad);
  lcd.clear(); lcd.print(gbuf); lcd.setCursor(0, 1); lcd.print(F("Bitir: ."));
  if (seriAcik()) Serial.println(F("OK satir modu: bitirmek icin tek basina . yazin"));
}

void duzenBitir() {
  uint8_t i = duzenIdx;
  duzenIdx = -1;
  if (duzenDegisti) eepromKaydet();
  duzenDegisti = false;
  bildir(F("Kaydedildi"), true);
  ledYazma();
  strcpy_P(gbuf, PSTR("duzen"));
  logEkle(gbuf, kayit[i].ad, true);
}

void duzenGirdi(char *s) {
  if (s[0] == '.' && s[1] == 0) { duzenBitir(); return; }
  uint8_t i = duzenIdx;
  if (duzenTemiz) {                           // yer yetmiyorsa eski icerik silinmez
    uint16_t eski = kayit[i].uzn ? kayit[i].uzn + 1 : 0;
    if ((uint16_t)strlen(s) + 1 > havuzBos() + eski) { bildirZ(F("Havuz dolu"), false); return; }
    icerikSil(i); duzenTemiz = false;
  }
  if (!icerikEkle(i, s, true)) { bildirZ(F("Havuz dolu"), false); return; }
  duzenDegisti = true;
  bFmt(gbuf, sizeof(gbuf), PSTR("%uB / %uB bos"), kayit[i].uzn, havuzBos());
  lcd.setCursor(0, 1); lcd.print(F("                ")); lcd.setCursor(0, 1); lcd.print(gbuf);
  if (seriAcik()) { Serial.print(F("OK ")); Serial.println(kayit[i].uzn); }
}

// ============================================================
//  DOSYA KOMUTLARI   (hepsi bool dondurur: basari)
// ============================================================

// OLUSTUR ad [metin]  (touch=false: var olani reddeder)    touch yol...  (touch=true)
bool cmdOlustur(char *p, bool touch) {
  if (touch) {
    if (!argCoz(p) || argN == 0) { hata(H_KULLANIM_HATA); return false; }
    bool ok = true;
    for (uint8_t k = 0; k < argN; k++) {
      bool yeni;
      int8_t s = yarat(arg[k], false, true, &yeni);
      if (s < 0) { ok = false; continue; }
      if (yeni) {
        bFmt(gbuf, sizeof(gbuf), PSTR("Olustur:%.8s"), kayit[s].ad);
        bildirR(gbuf, true);
        ledYazma();
      } else ledOkuma();
    }
    eepromKaydet();
    return ok;
  }
  char *ad = kelime(&p);
  p = bosluksuz(p);
  bool yeni;
  int8_t s = yarat(ad, false, false, &yeni);
  if (s < 0) return false;
  if (*p && !icerikEkle(s, p, false)) { kayitBosalt(s); hata(H_HAVUZ_DOLU); return false; }
  bFmt(gbuf, sizeof(gbuf), PSTR("Olustur:%.8s"), kayit[s].ad);
  bildirR(gbuf, true);
  ledYazma();
  eepromKaydet();
  return true;
}

bool cmdMkdir(char *p) {
  if (!argCoz(p) || argN == 0) { hata(H_KULLANIM_HATA); return false; }
  bool ok = true;
  for (uint8_t k = 0; k < argN; k++) {
    bool yeni;
    int8_t s = yarat(arg[k], true, false, &yeni);
    if (s < 0) { ok = false; continue; }
    bFmt(gbuf, sizeof(gbuf), PSTR("Klasor:%.9s"), kayit[s].ad);
    bildirR(gbuf, true);
    ledYazma();
  }
  eepromKaydet();
  return ok;
}

// Klasoru ve icindekileri siler. Salt okunur dosyalar zorla olmadikca kalir.
void kSilRek(uint8_t i, bool zorla) {
  if (kFolder(i))
    for (uint8_t j = 0; j < MAX_KAYIT; j++)
      if (j != i && kUsed(j) && kayit[j].ust == i) kSilRek(j, zorla);
  if (kFolder(i) && kCocuk(i) > 0) return;
  if (kFile(i)) {
    if (!yazilabilir(i) && !zorla) return;
    icerikSil(i);
  }
  kayitBosalt(i);
}

// mod 0: rm [-r] [-f] yol...   mod 1: rmdir yol...   mod 2: SIL (dosya veya bos klasor)
bool cmdRm(char *p, uint8_t mod) {
  if (!argCoz(p)) { hata(H_SECENEK_HATA); return false; }
  if (argN == 0) { hata(H_KULLANIM_HATA); return false; }
  bool zorla = secenek & S_F;
  bool ok = true;

  if (mod == 0 && argN == 1 && arg[0][0] == '*' && !arg[0][1]) {        // rm -rf * -y
    if (!(secenek & S_R) || !(secenek & S_Y)) { bildir(F("rm -rf * -y yaz"), false); return false; }
    for (uint8_t i = 0; i < MAX_KAYIT; i++)
      if (kUsed(i) && kayit[i].ust == curDir) kSilRek(i, zorla);
    ok = (kCocuk(curDir) == 0);
    bildir(ok ? F("Silindi") : F("Salt okunur kald"), ok);
    ledToplu();
    eepromKaydet();
    return ok;
  }

  for (uint8_t k = 0; k < argN; k++) {
    uint8_t ust; char ad[NAME_SIZE];
    if (!yolCoz(arg[k], &ust, ad)) { hata(H_YOL_YOK); ok = false; continue; }
    int8_t i = kBul(ad, ust);
    if (i < 0) { if (!zorla) { hata(H_BULUNAMADI); ok = false; } continue; }
    if (kFolder(i)) {
      if (mod == 0 && !(secenek & S_R)) { bildir(F("Klasor: -r gerek"), false); ok = false; continue; }
      if (mod != 0 && kCocuk(i) > 0) { bildir(F("Klasor dolu"), false); ok = false; continue; }
    } else if (mod == 1) { bildir(F("Klasor degil"), false); ok = false; continue; }
    if (kFile(i) && !yazilabilir(i) && !zorla) { hata(H_SALT_OKUNUR); ok = false; continue; }
    kSilRek(i, zorla);
    if (kUsed(i)) { hata(H_SALT_OKUNUR); ok = false; continue; }
    bFmt(gbuf, sizeof(gbuf), PSTR("Sil:%.12s"), ad);
    bildirR(gbuf, true);
    ledSilme();
  }
  if (curDir != KOK && !kUsed(curDir)) curDir = KOK;     // bulundugumuz klasor silindiyse koke don
  eepromKaydet();
  return ok;
}

// DUZENLE ad [metin] -> degistir      EKLE ad [metin] -> sona yeni satir ekle
// Metin yoksa satir moduna girer; '.' tek basina yazilinca biter.
bool cmdDuzenEkle(char *p, bool ekle) {
  char *ad = kelime(&p);
  p = bosluksuz(p);
  int8_t i = yolDosya(ad);
  if (i < 0 || !yazIzni(i)) return false;
  if (*p) {
    bool ok = ekle ? icerikEkle(i, p, true) : icerikDegistir(i, p);
    if (!ok) { hata(H_HAVUZ_DOLU); return false; }
    bFmt(gbuf, sizeof(gbuf), ekle ? PSTR("Ekle:%.10s") : PSTR("Duzen:%.9s"), kayit[i].ad);
    bildirR(gbuf, true);
    ledYazma();
    eepromKaydet();
    return true;
  }
  duzenBaslat(i, !ekle);
  return true;
}

bool goster(uint8_t i, bool eski) {
  bFmt(gbuf, sizeof(gbuf), PSTR("Gor:%.12s"), kayit[i].ad);
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(gbuf);
  if (kayit[i].uzn == 0) { lcd.setCursor(0, 1); lcd.print(F("(bos)")); }
  else kayanBaslat(i);
  if (seriAcik()) {
    if (eski) { Serial.print('['); Serial.print(kayit[i].ad); Serial.print(F("] (")); Serial.print(kayit[i].uzn); Serial.println(F("B):")); }
    Serial.println(icerik(i));
  }
  ledOkuma();
  return true;
}

// cat yol | cat yol > yol | cat yol >> yol | cat > yol | cat >> yol | cat /dev/ad [> yol]
// eski: GORUNTULE (Serial'de "[ad] (nB):" basligi basar)
bool cmdCat(char *p, bool eski) {
  bool ekle;
  char *hedef = yonlendir(p, &ekle);
  if (!argCoz(p)) { hata(H_SECENEK_HATA); return false; }
  if (hedef && !*hedef) { hata(H_HEDEF_YOK); return false; }

  if (argN == 0) {                                   // cat > yol : satir modu
    if (!hedef) { hata(H_KULLANIM_HATA); return false; }
    bool yeni;
    int8_t t = yarat(hedef, false, true, &yeni);
    if (t < 0 || !yazIzni(t)) return false;
    if (yeni) eepromKaydet();
    duzenBaslat(t, !ekle);
    return true;
  }

  const char *dev = devAd(arg[0]);
  if (dev) {                                         // aygit oku
    int8_t d = donBul(dev);
    if (d < 0) { hata(H_AYGIT_YOK); return false; }
    int8_t f = -1;
    bool yeni = false;
    if (hedef) {
      f = yarat(hedef, false, true, &yeni);
      if (f < 0 || !yazIzni(f)) return false;
    }
    bool ok = okuCekirdek(d, f, ekle);
    if (!ok && yeni) kayitBosalt(f);
    return ok;
  }

  int8_t s = yolDosya(arg[0]);
  if (s < 0) return false;
  if (!hedef) return goster(s, eski);

  bool yeni;
  int8_t t = yarat(hedef, false, true, &yeni);
  if (t < 0) return false;
  if (t == s) { bildir(F("Ayni dosya"), false); return false; }
  if (!yazIzni(t)) return false;
  bool ok = ekle ? icerikEkleDosya(t, s, true) : icerikDegistirDosya(t, s);
  if (!ok) { if (yeni) kayitBosalt(t); hata(H_HAVUZ_DOLU); return false; }
  bildir(F("Yazildi"), true);
  ledYazma();
  eepromKaydet();
  return true;
}

// echo "metin" [> yol | >> yol | > /dev/ad]
bool cmdEcho(char *p) {
  bool ekle;
  char *hedef = yonlendir(p, &ekle);
  char *t = metinHazirla(p);
  if (!hedef) {
    lcd.clear();
    for (uint8_t k = 0; k < 32 && t[k]; k++) {
      lcd.setCursor(k % 16, k / 16);
      lcd.print(t[k] == '\n' ? ' ' : t[k]);
    }
    if (seriAcik()) Serial.println(t);
    return true;
  }
  if (!*hedef) { hata(H_HEDEF_YOK); return false; }
  const char *dev = devAd(hedef);
  if (dev) {
    int8_t d = donBul(dev);
    if (d < 0) { hata(H_AYGIT_YOK); return false; }
    return donYazDeger(d, t);
  }
  bool yeni;
  int8_t f = yarat(hedef, false, true, &yeni);
  if (f < 0 || !yazIzni(f)) return false;
  bool ok = ekle ? icerikEkle(f, t, true) : icerikDegistir(f, t);
  if (!ok) { if (yeni) kayitBosalt(f); hata(H_HAVUZ_DOLU); return false; }
  bFmt(gbuf, sizeof(gbuf), PSTR("Yazildi:%.8s"), kayit[f].ad);
  bildirR(gbuf, true);
  ledYazma();
  eepromKaydet();
  return true;
}

bool donListe();

// ls [-l] [yol]   (mod 1: eski LISTE biciminde)
bool cmdLs(char *p, uint8_t mod) {
  if (!argCoz(p)) { hata(H_SECENEK_HATA); return false; }
  bool uzun = (secenek & S_L);
  uint8_t dugum = curDir;
  int8_t tek = -1;
  if (argN) {
    if (strcmp_P(arg[0], PSTR("/dev")) == 0 || strcmp_P(arg[0], PSTR("/dev/")) == 0) return donListe();
    if (!yolDugum(arg[0], &dugum)) { hata(H_YOL_YOK); return false; }
    if (dugum != KOK && kFile(dugum)) tek = dugum;
  }
  uint8_t n = 0;
  for (uint8_t i = 0; i < MAX_KAYIT; i++)
    if (tek >= 0 ? (i == tek) : (kUsed(i) && kayit[i].ust == dugum)) n++;

  if (seriAcik()) {
    for (uint8_t i = 0; i < MAX_KAYIT; i++) {
      if (!(tek >= 0 ? (i == tek) : (kUsed(i) && kayit[i].ust == dugum))) continue;
      if (mod == 1) {
        if (kFolder(i)) { Serial.print('['); Serial.print(kayit[i].ad); Serial.print(F("] (")); Serial.print(kCocuk(i)); Serial.println(F(" oge)")); }
        else { Serial.print(kayit[i].ad); Serial.print(F(" (")); Serial.print(kayit[i].uzn); Serial.println(F("B)")); }
        continue;
      }
      if (uzun) {
        Serial.print(kFolder(i) ? F("drwx ") : (yazilabilir(i) ? F("-rw- ") : F("-r-- ")));
        Serial.print(kFolder(i) ? kCocuk(i) : kayit[i].uzn); Serial.print(' ');
      }
      Serial.print(kayit[i].ad);
      if (kFolder(i)) Serial.print('/');
      Serial.println();
    }
    if (!n) Serial.println(F("(bos)"));
  }
  lcd.clear(); lcd.print(F("Liste...")); progressBar(100);
  ledOkuma();
  if (!n) { lcd.clear(); lcd.print(F("Bos")); return true; }
  for (uint8_t i = 0; i < MAX_KAYIT; i++) {
    if (!(tek >= 0 ? (i == tek) : (kUsed(i) && kayit[i].ust == dugum))) continue;
    lcd.clear(); lcd.setCursor(0, 0);
    if (kFolder(i)) { lcd.print('['); lcd.print(kayit[i].ad); lcd.print(']'); bFmt(gbuf, sizeof(gbuf), PSTR("Klasor %u oge"), kCocuk(i)); }
    else {
      lcd.print(kayit[i].ad);
      bFmt(gbuf, sizeof(gbuf), yazilabilir(i) ? PSTR("%uB") : PSTR("RO %uB"), kayit[i].uzn);
    }
    lcd.setCursor(0, 1); lcd.print(gbuf);
    delay(1200);
  }
  return true;
}

// grep [-r] kelime [yol]  -> eslesen SATIRLAR      mod 1 (ARA kelime): tum dosyalarda, yalniz dosya adlari
bool cmdGrep(char *p, uint8_t mod) {
  const char *aranan;
  uint8_t dugum = curDir;
  bool rek = false;
  int8_t tek = -1;
  if (mod == 1) {
    aranan = bosluksuz(p);
    dugum = KOK; rek = true;
    if (!*aranan) { bildir(F("Kelime bos"), false); return false; }
  } else {
    if (!argCoz(p) || argN == 0) { hata(H_KULLANIM_HATA); return false; }
    aranan = arg[0];
    rek = secenek & S_R;
    if (argN > 1) {
      uint8_t d;
      if (!yolDugum(arg[1], &d)) { hata(H_YOL_YOK); return false; }
      if (d != KOK && kFile(d)) tek = d; else dugum = d;
    }
  }
  bool bulundu = false;
  for (uint8_t i = 0; i < MAX_KAYIT; i++) {
    if (!kFile(i) || kayit[i].uzn == 0) continue;
    if (tek >= 0 ? (i != tek) : !kapsam(i, dugum, rek)) continue;
    char *c = icerik(i);
    bool buldu = false;
    for (;;) {
      char *e = strchr(c, '\n');
      char sv = 0;
      if (e) { sv = *e; *e = 0; }              // satiri gecici olarak sonlandir
      if (strstr(c, aranan)) {
        if (!buldu) {
          if (mod == 1) {
            lcdIkiFR(F("Bulundu:"), kayit[i].ad);
            if (seriAcik()) { Serial.print(F("ARA -> ")); Serial.println(kayit[i].ad); }
          } else { strncpy(gbuf, c, 16); gbuf[16] = 0; lcdIkiR(kayit[i].ad, gbuf); }
        }
        if (mod == 0 && seriAcik()) { Serial.print(kayit[i].ad); Serial.print(':'); Serial.println(c); }
        buldu = true;
      }
      if (e) *e = sv;
      if (!e) break;
      c = e + 1;
    }
    if (buldu) { bulundu = true; delay(1500); }
  }
  if (!bulundu) { hata(H_BULUNAMADI); return false; }
  ledOkuma();
  return true;
}

// stat yol | BOYUT yol
bool cmdStat(char *p) {
  char *y = kelime(&p);
  uint8_t d;
  if (!*y || !yolDugum(y, &d) || d == KOK) { hata(H_BULUNAMADI); return false; }
  if (kFolder(d)) bFmt(gbuf, sizeof(gbuf), PSTR("%u oge"), kCocuk(d));
  else bFmt(gbuf, sizeof(gbuf), yazilabilir(d) ? PSTR("%uB rw") : PSTR("%uB r-"), kayit[d].uzn);
  lcdIkiFR(F("Boyut:"), gbuf);
  if (seriAcik()) { Serial.print(F("BOYUT ")); Serial.print(kayit[d].ad); Serial.print(F(" -> ")); Serial.println(gbuf); }
  ledOkuma();
  return true;
}

bool cmdTemizle(char *p) {
  if (strcasecmp_P(kelime(&p), PSTR("EVET")) != 0) { bildir(F("TEMIZLE EVET yaz"), false); return false; }
  memset(kayit, 0, sizeof(kayit));
  memset(havuz, 0, sizeof(havuz));
  curDir = KOK;
  bildir(F("Tumu silindi"), true);
  ledToplu();
  eepromKaydet();
  return true;
}

bool cmdCd(char *p) {
  char *y = kelime(&p);
  uint8_t d = KOK;                                   // 'cd' tek basina kok klasore gider
  if (*y && (!yolDugum(y, &d) || (d != KOK && !kFolder(d)))) { hata(H_KLASOR_YOK); return false; }
  curDir = d;
  char yol[40];
  yolYaz(curDir, yol, sizeof(yol));
  uint8_t n = strlen(yol);
  lcdIkiFR(F("Yol:"), n > 16 ? yol + n - 16 : yol);
  if (seriAcik()) { Serial.print(F("OK ")); Serial.println(yol); }
  return true;
}

bool cmdPwd() {
  char yol[40];
  yolYaz(curDir, yol, sizeof(yol));
  uint8_t n = strlen(yol);
  lcdIkiFR(F("Yol:"), n > 16 ? yol + n - 16 : yol);
  if (seriAcik()) Serial.println(yol);
  return true;
}

// mod 0: mv kaynak hedef (hedef klasorse icine tasir, degilse yeniden adlandirir/tasir)
// mod 1: YENIAD (yalniz yeniden adlandirma)     mod 2: TASI (yalniz dosyayi var olan klasore)
bool cmdMv(char *p, uint8_t mod) {
  if (!argCoz(p) || argN != 2) { hata(H_KULLANIM_HATA); return false; }
  uint8_t sust; char sad[NAME_SIZE];
  if (!yolCoz(arg[0], &sust, sad)) { hata(H_YOL_YOK); return false; }
  int8_t i = kBul(sad, sust);
  if (i < 0) { hata(H_BULUNAMADI); return false; }
  if (mod == 2 && !kFile(i)) { bildir(F("Dosya yok"), false); return false; }

  uint8_t hust; char had[NAME_SIZE];
  uint8_t dn;
  bool dvar = yolDugum(arg[1], &dn);
  if (dvar && (dn == KOK || kFolder(dn))) {          // var olan klasor: icine tasi
    if (mod == 1) { hata(H_ZATEN_VAR); return false; }
    hust = dn;
    strcpy(had, kayit[i].ad);
  } else {
    if (mod == 2) { hata(H_KLASOR_YOK); return false; }
    if (dvar) { hata(H_ZATEN_VAR); return false; }
    if (!yolCoz(arg[1], &hust, had)) { hata(H_YOL_YOK); return false; }
  }
  if (!adUygun(hust, had)) return false;
  bool ayniYer = (hust == kayit[i].ust && strcmp(had, kayit[i].ad) == 0);
  if (!ayniYer && kBul(had, hust) >= 0) { bildir(F("Hedefte ad var"), false); return false; }
  if (kFolder(i))                                    // klasoru kendi icine tasima
    for (uint8_t d = hust, n = 0; d != KOK && d < MAX_KAYIT && n <= MAX_KAYIT; d = kayit[d].ust, n++)
      if (d == i) { bildir(F("Kendine tasinmaz"), false); return false; }
  strncpy(kayit[i].ad, had, NAME_SIZE - 1);
  kayit[i].ad[NAME_SIZE - 1] = 0;
  kayit[i].ust = hust;
  bildir(mod == 1 ? F("Yeni ad verildi") : F("Tasindi"), true);
  ledYazma();
  eepromKaydet();
  return true;
}

// cp kaynak hedef | KOPYALA kaynak hedef   (hedef klasorse icine kopyalar)
bool cmdCp(char *p) {
  if (!argCoz(p) || argN != 2) { hata(H_KULLANIM_HATA); return false; }
  int8_t i = yolDosya(arg[0]);
  if (i < 0) return false;
  uint16_t gerek = kayit[i].uzn ? kayit[i].uzn + 1 : 0;
  if (gerek > havuzBos()) { hata(H_HAVUZ_DOLU); return false; }
  bool yeni;
  int8_t s;
  uint8_t dn;
  if (yolDugum(arg[1], &dn) && (dn == KOK || kFolder(dn))) s = yaratIn(dn, kayit[i].ad, false, false, &yeni);
  else s = yarat(arg[1], false, false, &yeni);
  if (s < 0) return false;
  if (kayit[i].uzn) {
    kayit[s].ofs = havuzKullanilan();
    memcpy(havuz + kayit[s].ofs, havuz + kayit[i].ofs, kayit[i].uzn + 1);
    kayit[s].uzn = kayit[i].uzn;
    kayit[s].crc = kayit[i].crc;
  }
  bildir(F("Kopyalandi"), true);
  ledYazma();
  eepromKaydet();
  return true;
}

// chmod +w yol | chmod -w yol   (-w: salt okunur)
bool cmdChmod(char *p) {
  char *m = kelime(&p);
  char *y = kelime(&p);
  bool ro;
  if (strcmp_P(m, PSTR("-w")) == 0) ro = true;
  else if (strcmp_P(m, PSTR("+w")) == 0) ro = false;
  else { bildir(F("chmod +w | -w"), false); return false; }
  int8_t i = yolDosya(y);
  if (i < 0) return false;
  if (ro) kayit[i].bayrak |= B_SALTOKUR; else kayit[i].bayrak &= ~B_SALTOKUR;
  bildir(ro ? F("Salt okunur") : F("Yazilabilir"), true);
  ledYazma();
  eepromKaydet();
  return true;
}

// ============================================================
//  SISTEM KOMUTLARI
// ============================================================

const __FlashStringHelper* eeMetin(uint8_t d) {
  switch (d) {
    case EE_OK:    return F("saglam");
    case EE_YOK:   return F("veri yok");
    case EE_TABLO: return F("tablo bozuk");
    case EE_YARIM: return F("yazim yarim kalmis");
    case EE_BOZUK: return F("bozuk dosya var");
  }
  return F("kapali");
}

bool cmdSistem() {
  bFmt(gbuf, sizeof(gbuf), PSTR("Oge:%u/%u Don:%u"), kSay(), MAX_KAYIT, donSay());
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(gbuf);
  bFmt(gbuf, sizeof(gbuf), PSTR("Bos:%uB R:%d"), havuzBos(), bosRam());
  lcd.setCursor(0, 1); lcd.print(gbuf);
  if (kirli) { lcd.setCursor(15, 0); lcd.print('*'); }          // * = EEPROM'a yazilmamis degisiklik
  if (seriAcik()) {
    char yol[40]; yolYaz(curDir, yol, sizeof(yol));
    Serial.print(F("SISTEM oge:")); Serial.print(kSay()); Serial.print('/'); Serial.print(MAX_KAYIT);
    Serial.print(F(" (dosya ")); Serial.print(kDosyaSay()); Serial.print(F(", klasor ")); Serial.print(kSay() - kDosyaSay()); Serial.println(')');
    Serial.print(F("  havuz bos:")); Serial.print(havuzBos()); Serial.print('/'); Serial.print(HAVUZ_BOYUTU);
    Serial.print(F("B  ram bos:")); Serial.print(bosRam()); Serial.println('B');
    Serial.print(F("  eeprom:")); Serial.print(kalici ? F("ACIK") : F("KAPALI")); Serial.print(F(" (")); Serial.print(eeMetin(eeDurum)); Serial.println(')');
    Serial.print(F("  onbellek:")); Serial.print(onbellek ? 1 : 0); Serial.print(F(" bekleyen:")); Serial.println(kirli ? 1 : 0);
    Serial.print(F("  debug:")); Serial.print(debugMod ? 1 : 0); Serial.print(F(" seriyanit:")); Serial.print(seriYanit ? 1 : 0);
    Serial.print(F(" donanim:")); Serial.print(donSay()); Serial.print(F(" yol:")); Serial.println(yol);
  }
  ledOkuma();
  return true;
}

bool cmdDf() {
  uint16_t kull = havuzKullanilan();
  bFmt(gbuf, sizeof(gbuf), PSTR("Kul:%uB/%uB"), kull, HAVUZ_BOYUTU);
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(gbuf);
  bFmt(gbuf, sizeof(gbuf), PSTR("Bos:%uB %u%%"), havuzBos(), (uint16_t)((uint32_t)kull * 100 / HAVUZ_BOYUTU));
  lcd.setCursor(0, 1); lcd.print(gbuf);
  if (kirli) lcd.print(F(" *"));
  if (seriAcik()) {
    Serial.println(F("Dosya sistemi  Boyut  Kullanilan  Bos"));
    Serial.print(F("havuz          ")); Serial.print(HAVUZ_BOYUTU); Serial.print(F("    ")); Serial.print(kull);
    Serial.print(F("         ")); Serial.println(havuzBos());
  }
  ledOkuma();
  return true;
}

bool cmdFree() {
  bFmt(gbuf, sizeof(gbuf), PSTR("bos:%dB/2048B"), bosRam());
  lcdIkiFR(F("RAM"), gbuf);
  if (seriAcik()) { Serial.print(F("RAM toplam:2048B bos:")); Serial.print(bosRam()); Serial.println('B'); }
  ledOkuma();
  return true;
}

bool cmdUname() {
  lcdIkiFF(F("SoftArchX OS 3.2"), F("ATmega328P"));
  if (seriAcik()) Serial.println(F("SoftArchX OS 3.2 ATmega328P 16MHz"));
  ledOkuma();
  return true;
}

bool cmdUptime() {
  unsigned long s = millis() / 1000UL;
  bFmt(gbuf, sizeof(gbuf), PSTR("%um %us"), (unsigned)(s / 60UL), (unsigned)(s % 60UL));
  lcdIkiFR(F("up"), gbuf);
  if (seriAcik()) { Serial.print(F("up ")); Serial.println(gbuf); }
  ledOkuma();
  return true;
}

// history (mod=true: debug gerekmez)   LOG (debug gerekir)
bool cmdLog(bool linux) {
  if (!linux && !debugMod) { lcd.clear(); lcd.print(F("Log kapali")); return true; }
  lcd.clear(); lcd.print(F("Gecmis")); delay(800);
  for (uint8_t i = 0; i < 3; i++) {
    if (!logK[i][0]) continue;
    strncpy(gbuf, logK[i], 16); gbuf[16] = 0;
    lcdIkiFR(F("Log:"), gbuf);
    if (seriAcik()) Serial.println(logK[i]);
    delay(1500);
  }
  return true;
}

bool cmdSet(char *p) {
  char *a = kelime(&p);
  if (strcmp_P(a, PSTR("-x")) == 0) debugMod = true;
  else if (strcmp_P(a, PSTR("+x")) == 0) debugMod = false;
  else { bildir(F("set -x | +x"), false); return false; }
  bildir(debugMod ? F("Debug:ACIK") : F("Debug:KAPALI"), true);
  return true;
}

bool cmdFsck() {
  uint8_t toplam = 0, bozuk = 0;
  uint8_t d = eepromDogrula(&toplam, &bozuk);
  bool ok = (d == EE_OK);
  if (d == EE_KAPALI) { bildirZ(F("EEPROM kapali"), false); return false; }
  bFmt(gbuf, sizeof(gbuf), PSTR("%u dosya, %u bozuk"), toplam, bozuk);
  lcd.clear(); lcd.setCursor(0, 0); lcd.print(ok ? F("EEPROM saglam") : F("EEPROM SORUNLU"));
  lcd.setCursor(0, 1); lcd.print(gbuf);
  Serial.print(ok ? F("OK ") : F("HATA ")); Serial.print(F("DOGRULA: ")); Serial.print(eeMetin(d));
  Serial.print(F(" (")); Serial.print(gbuf); Serial.println(')');
  if (kirli) Serial.println(F("NOT: onbellekte bekleyen degisiklik var (once sync)"));
  if (ok) ledOkuma(); else ledBlink(1, 500);
  return ok;
}

// mount: kalici depolamayi ac (once EEPROM'daki eski veri geri yuklenir)  umount: kapat
bool kaliciAyarla(bool ac) {
  if (ac) {
    kalici = true;
    bool yuklendi = false;
    if (kSay() == 0 && donSay() == 0) {              // bos RAM: once eski veriyi geri yukle
      eeDurum = eepromVeriYukle();
      yuklendi = (kSay() > 0 || donSay() > 0);
    }
    eepromYaz();                                     // kalici aciliyor: hemen yaz
    bildir(yuklendi ? F("EE:geri yuklendi") : F("EEPROM:ACIK"), true);
  } else {
    if (kirli) eepromYaz();                          // kapatirken once sync
    kalici = false;
    kirli = false;
    eepromAyarKaydet();
    eeDurum = EE_KAPALI;
    bildir(F("EEPROM:KAPALI"), true);
  }
  return true;
}

void seriYanitAyarla(bool ac) {
  seriYanit = ac;
  eepromAyarKaydet();
  bildirZ(ac ? F("SeriYanit:ACIK") : F("SeriYanit:KAPALI"), true);
}

// Onbellek kapanirken bekleyen degisiklikler once EEPROM'a yazilir
bool onbellekAyarla(bool ac) {
  if (!ac && kirli) eepromYaz();
  onbellek = ac;
  eepromAyarKaydet();
  bildir(ac ? F("Onbellek:ACIK") : F("Onbellek:KAPALI"), true);
  return true;
}

bool cmdAyarlar(char *p) {
  char *opt = kelime(&p);
  char *val = kelime(&p);
  bool ac;
  if (strcasecmp_P(val, PSTR("/on")) == 0) ac = true;
  else if (strcasecmp_P(val, PSTR("/off")) == 0) ac = false;
  else { hata(H_AYAR_HATA); return false; }
  if (strcasecmp_P(opt, PSTR("-KaliciDosyaSaklama")) == 0) return kaliciAyarla(ac);
  if (strcasecmp_P(opt, PSTR("-SeriYanit")) == 0) { seriYanitAyarla(ac); return true; }
  if (strcasecmp_P(opt, PSTR("-OnBellek")) == 0) return onbellekAyarla(ac);
  hata(H_AYAR_HATA);
  return false;
}

// sysctl [seriyanit=0|1] [kalici=0|1] [debug=0|1]    (argumansiz: degerleri gosterir)
bool cmdSysctl(char *p) {
  char *kv = kelime(&p);
  if (!*kv) {
    bFmt(gbuf, sizeof(gbuf), PSTR("seri=%d kalici=%d"), seriYanit ? 1 : 0, kalici ? 1 : 0);
    lcdIkiFR(F("sysctl"), gbuf);
    if (seriAcik()) {
      Serial.print(F("seriyanit=")); Serial.println(seriYanit ? 1 : 0);
      Serial.print(F("kalici=")); Serial.println(kalici ? 1 : 0);
      Serial.print(F("cache=")); Serial.println(onbellek ? 1 : 0);
      Serial.print(F("debug=")); Serial.println(debugMod ? 1 : 0);
    }
    return true;
  }
  char *eq = strchr(kv, '=');
  if (!eq || (eq[1] != '0' && eq[1] != '1') || eq[2]) { bildir(F("sysctl anahtar=0|1"), false); return false; }
  *eq = 0;
  bool ac = (eq[1] == '1');
  if (strcasecmp_P(kv, PSTR("seriyanit")) == 0) { seriYanitAyarla(ac); return true; }
  if (strcasecmp_P(kv, PSTR("kalici")) == 0) return kaliciAyarla(ac);
  if (strcasecmp_P(kv, PSTR("cache")) == 0 || strcasecmp_P(kv, PSTR("onbellek")) == 0) return onbellekAyarla(ac);
  if (strcasecmp_P(kv, PSTR("debug")) == 0) { debugMod = ac; bildir(ac ? F("Debug:ACIK") : F("Debug:KAPALI"), true); return true; }
  bildir(F("Anahtar yok"), false);
  return false;
}

bool donDurdurHepsi();

bool sifirlaYap() {
  lcd.clear(); lcd.print(F("Sifirlaniyor...")); progressBar(40);
  for (uint8_t i = 0; i < MAX_DONANIM; i++) donDurdur(i);
  memset(kayit, 0, sizeof(kayit));
  memset(havuz, 0, sizeof(havuz));
  for (uint8_t i = 0; i < 3; i++) logK[i][0] = 0;
  curDir = KOK; kalici = false; debugMod = false; seriYanit = false; onbellek = false; kirli = false;
  eeDurum = EE_KAPALI; eeAtilan = 0;
  digitalWrite(LED_PIN, HIGH);
  for (int a = 0; a < EE_HAVUZ_ADDR + HAVUZ_BOYUTU; a++) EEPROM.update(a, 0xFF);
  digitalWrite(LED_PIN, LOW);
  ledToplu();
  lcdIkiFF(F("Sifirlama tamam"), F("EEPROM silindi"));
  delay(1500);
  lcd.clear(); lcd.print(F("Sistem Hazir"));
  if (seriAcik()) Serial.println(F("OK sifirlandi"));
  return true;
}

bool cmdSifirla(char *p) {
  if (strcasecmp_P(kelime(&p), PSTR("EVET")) != 0) { bildir(F("SIFIRLA EVET yaz"), false); return false; }
  return sifirlaYap();
}

bool cmdMkfs(char *p) {
  if (!argCoz(p) || !(secenek & S_Y)) { bildir(F("mkfs -y yaz"), false); return false; }
  return sifirlaYap();
}

// ---------- Donanim komutlari ----------

bool donEkle(char *p) {
  char *ad = kelime(&p);
  char *tur = kelime(&p);
  char *a1 = kelime(&p);
  char *a2 = kelime(&p);
  uint8_t len = strlen(ad);
  if (len == 0 || len >= DON_AD) { hata(H_GECERSIZ_AD); return false; }
  if (donBul(ad) >= 0) { hata(H_ZATEN_VAR); return false; }
  int8_t s = donBos();
  if (s < 0) { bildir(F("Donanim dolu"), false); return false; }
  strUpper(tur);
  int8_t t = turBul(tur);
  if (t <= 0) { bildir(F("Tur HATA"), false); return false; }
  uint8_t p1 = pinCoz(a1), p2 = 0;
  if (p1 == 255) { hata(H_PIN_GECERSIZ); return false; }
  if (t == D_ANALOG && p1 < 14) { bildir(F("Analog: A0-A5"), false); return false; }
  if (t == D_MESAFE) {
    p2 = pinCoz(a2);
    if (p2 == 255 || p2 == p1) { hata(H_PIN_GECERSIZ); return false; }
  }
  if (pinKullanimda(p1) || (t == D_MESAFE && pinKullanimda(p2))) { bildir(F("Pin kullanimda"), false); return false; }
  memset(&don[s], 0, sizeof(Donanim));
  strncpy(don[s].ad, ad, DON_AD - 1);
  don[s].tur = t; don[s].p1 = p1; don[s].p2 = p2;
  donBaslat(s);
  bFmt(gbuf, sizeof(gbuf), PSTR("Donanim:%.8s"), ad);
  bildirR(gbuf, true);
  ledYazma();
  eepromKaydet();
  return true;
}

bool donSil(char *p) {
  char *ad = kelime(&p);
  int8_t i = donBul(ad);
  if (i < 0) { hata(H_DONANIM_YOK); return false; }
  donDurdur(i);
  bildir(F("Donanim silindi"), true);
  ledSilme();
  eepromKaydet();
  return true;
}

bool donListe() {
  uint8_t n = donSay();
  char a[4], b[4];
  for (uint8_t i = 0; i < MAX_DONANIM; i++) {
    if (!don[i].tur) continue;
    pinMetin(a, don[i].p1);
    if (seriAcik()) {
      Serial.print(don[i].ad); Serial.print(' '); Serial.print((const __FlashStringHelper*)turPtr(don[i].tur));
      Serial.print(F(" pin ")); Serial.print(a);
      if (don[i].tur == D_MESAFE) { pinMetin(b, don[i].p2); Serial.print(F(",")); Serial.print(b); }
      Serial.println();
    }
  }
  if (!n) { hata(H_DONANIM_YOK); return false; }
  for (uint8_t i = 0; i < MAX_DONANIM; i++) {
    if (!don[i].tur) continue;
    pinMetin(a, don[i].p1);
    strcpy_P(gbuf, turPtr(don[i].tur));
    uint8_t k = strlen(gbuf);
    gbuf[k++] = ' '; strcpy(gbuf + k, a); k += strlen(a);
    if (don[i].tur == D_MESAFE) { pinMetin(b, don[i].p2); gbuf[k++] = '/'; strcpy(gbuf + k, b); }
    lcdIkiR(don[i].ad, gbuf);
    delay(1500);
  }
  return true;
}

bool cmdDonanim(char *p) {
  char *alt = kelime(&p);
  if (strcasecmp_P(alt, PSTR("EKLE")) == 0)  return donEkle(p);
  if (strcasecmp_P(alt, PSTR("SIL")) == 0)   return donSil(p);
  if (strcasecmp_P(alt, PSTR("LISTE")) == 0) return donListe();
  bildir(F("DONANIM HATA"), false);
  return false;
}

// OKU donanim [dosya]  -> degeri gosterir, dosya verilirse "ad=deger" satiri ekler
bool cmdOku(char *p) {
  char *ad = kelime(&p);
  char *dosya = kelime(&p);
  int8_t i = donBul(ad);
  if (i < 0) { hata(H_DONANIM_YOK); return false; }
  int8_t f = -1;
  if (*dosya) {
    f = yolDosya(dosya);
    if (f < 0 || !yazIzni(f)) return false;
  }
  return okuCekirdek(i, f, true);
}

bool cmdYaz(char *p) {
  char *ad = kelime(&p);
  char *dg = kelime(&p);
  int8_t i = donBul(ad);
  if (i < 0) { hata(H_DONANIM_YOK); return false; }
  return donYazDeger(i, dg);
}

bool cmdIzle(char *p) {
  int8_t i = donBul(kelime(&p));
  if (i < 0) { hata(H_DONANIM_YOK); return false; }
  return izleCekirdek(i);
}

// tail -f /dev/ad
bool cmdTail(char *p) {
  if (!argCoz(p) || argN != 1 || !(secenek & S_F)) { bildir(F("tail -f /dev/ad"), false); return false; }
  const char *dev = devAd(arg[0]);
  int8_t d = dev ? donBul(dev) : -1;
  if (d < 0) { hata(H_AYGIT_YOK); return false; }
  return izleCekirdek(d);
}

// ============================================================
//  OLCUM: watch, sync
// ============================================================

// "2" "0.5" "1.5" -> milisaniye (0.1 - 3600 sn, en fazla bir ondalik basamak)
bool saniyeMs(const char *s, uint32_t *ms) {
  uint32_t ip = 0;
  uint8_t dd = 0, ondN = 0;
  bool nokta = false;
  for (; *s; s++) {
    if (*s == '.' && !nokta) { nokta = true; continue; }
    if (*s < '0' || *s > '9') return false;
    if (!nokta) { ip = ip * 10 + (*s - '0'); if (ip > 3600) return false; }
    else if (ondN++ == 0) dd = *s - '0';
    else return false;
  }
  uint32_t m = ip * 1000UL + dd * 100UL;
  if (m < 100 || m > 3600000UL) return false;
  *ms = m;
  return true;
}

// Dosyanin ilk satirini siler (halka kayit icin). Tek satir kaldiysa dosyayi bosaltir.
bool ilkSatiriSil(uint8_t i) {
  if (kayit[i].uzn == 0) return false;
  char *c = icerik(i);
  char *e = strchr(c, '\n');
  if (!e) { icerikSil(i); return true; }
  uint16_t k = (e - c) + 1;
  memmove(c, c + k, kayit[i].uzn - k + 1);
  kayit[i].uzn -= k;
  kCrcGuncelle(i);
  havuzSikistir();
  return true;
}

// watch [-n sn] [-c adet] [-r] /dev/ad [>> dosya | > dosya]
//   -n  olcum araligi, saniye (0.1 - 3600, varsayilan 1)
//   -c  olcum sayisi (verilmezse seri porta bir sey gelene kadar surer)
//   -r  dosya dolunca en eski satiri siler (halka kayit); yoksa dolunca durur
// Her olcum "ad=deger" satiri olarak seri porta (dosyaya yonlendirilmediyse her zaman) ve
// dosyaya yazilir. EEPROM'a olcum basina degil, bitince / sync'te yazilir.
bool cmdWatch(char *p) {
  bool ekle;
  char *hedef = yonlendir(p, &ekle);
  uint32_t aralik = 1000;
  uint16_t adet = 0;
  bool halka = false;
  char *dv = NULL;
  for (;;) {
    char *t = kelime(&p);
    if (!*t) break;
    if (strcmp_P(t, PSTR("-n")) == 0) {
      if (!saniyeMs(kelime(&p), &aralik)) { bildir(F("-n 0.1 - 3600"), false); return false; }
    } else if (strcmp_P(t, PSTR("-c")) == 0) {
      int a = atoi(kelime(&p));
      if (a < 1) { bildir(F("-c adet HATA"), false); return false; }
      adet = a;
    } else if (strcmp_P(t, PSTR("-r")) == 0) halka = true;
    else if (!dv) dv = t;
    else { hata(H_KULLANIM_HATA); return false; }
  }
  if (!dv) { hata(H_KULLANIM_HATA); return false; }
  const char *ad = devAd(dv);
  int8_t d = donBul(ad ? ad : dv);
  if (d < 0) { hata(H_AYGIT_YOK); return false; }
  int8_t f = -1;
  if (hedef) {
    if (!*hedef) { hata(H_HEDEF_YOK); return false; }
    bool yeni;
    f = yarat(hedef, false, true, &yeni);
    if (f < 0 || !yazIzni(f)) return false;
    if (!ekle) icerikSil(f);                       // '>' : dosyayi bastan yaz
  }

  uint16_t tur = 0, gecerli = 0;
  int32_t toplam = 0;
  int16_t mn = 32767, mx = -32768;
  bool dur = false, doldu = false;
  unsigned long sonraki = millis();
  while (!dur && (adet == 0 || tur < adet)) {
    while (!dur && (long)(millis() - sonraki) < 0) {          // bekle; tus gelirse dur
      if (Serial.available()) dur = true;
      else { otoSync(); delay(5); }
    }
    if (dur) break;
    sonraki += aralik;
    tur++;
    int16_t v = donOku(d);
    if (don[d].tur == D_MESAFE && v < 0) continue;            // menzil disi: sayilmaz
    gecerli++; toplam += v;
    if (v < mn) mn = v;
    if (v > mx) mx = v;
    degerMetin(d, v);
    lcd.clear(); lcd.setCursor(0, 0); lcd.print(don[d].ad); lcd.print(' '); lcd.print(tur);
    lcd.setCursor(0, 1); lcd.print(gbuf);
    if (f < 0 || seriAcik()) { Serial.print(don[d].ad); Serial.print('='); Serial.println(v); }
    if (f >= 0) {
      char satir[20];
      bFmt(satir, sizeof(satir), PSTR("%s=%d"), don[d].ad, v);
      while (!icerikEkle(f, satir, true)) {
        if (!halka || !ilkSatiriSil(f)) { doldu = true; break; }
      }
      if (doldu) dur = true; else if (kalici) kirliIsaretle();
    }
  }
  while (Serial.available()) Serial.read();
  if (f >= 0) eepromKaydet();
  if (gecerli == 0) { bildir(F("Olcum yok"), false); return false; }

  char b2[18];
  bFmt(gbuf, sizeof(gbuf), PSTR("n=%u ort=%d"), gecerli, (int)(toplam / gecerli));
  bFmt(b2, sizeof(b2), PSTR("min=%d max=%d"), mn, mx);
  lcdIkiR(gbuf, b2);
  if (f < 0 || seriAcik()) { Serial.print(F("OK watch ")); Serial.print(gbuf); Serial.print(' '); Serial.println(b2); }
  if (doldu) { delay(1500); hata(H_HAVUZ_DOLU); return false; }
  ledOkuma();
  return true;
}

// sync: bekleyen degisiklikleri EEPROM'a yazar (yalniz net fark)
bool cmdSync() {
  if (!kalici) { bildir(F("EEPROM kapali"), false); return false; }
  eepromYaz();
  if (eeYazilan == 0) strcpy_P(gbuf, PSTR("Degisiklik yok"));
  else bFmt(gbuf, sizeof(gbuf), PSTR("Yazilan: %uB"), eeYazilan);
  lcdIkiFR(F("Sync tamam"), gbuf);
  if (seriAcik()) { Serial.print(F("OK sync: ")); Serial.println(gbuf); }
  ledOkuma();
  return true;
}

// ============================================================
//  YARDIM
// ============================================================

void cmdHelp(char *p) {
  if (strcasecmp_P(kelime(&p), PSTR("-eski")) == 0) {
    lcd.clear(); lcd.print(F("Komut:YARDIM"));
    Serial.println(F("=== SoftArchX OS 3.2 (eski komutlar) ==="));
    Serial.println(F("OLUSTUR ad [metin]  SIL  BOYUT  LISTE  ARA kelime  GORUNTULE  KLASOR  CD  YOL"));
    Serial.println(F("DUZENLE|EKLE ad [metin]  (metin yoksa satir modu, tek basina . ile biter)"));
    Serial.println(F("YENIAD eski yeni  KOPYALA k h  TASI dosya klasor|..|/  TEMIZLE EVET"));
    Serial.println(F("DONANIM EKLE|SIL|LISTE  OKU ad [dosya]  YAZ ad deger  IZLE ad"));
    Serial.println(F("SISTEM  DEBUG-MOD  LOG  PING  DOGRULA  SIFIRLA EVET"));
    Serial.println(F("AYARLAR -KaliciDosyaSaklama|-SeriYanit|-OnBellek /on|/off"));
    Serial.println(F("Karsiliklar: OLUSTUR=touch SIL=rm LISTE=ls ARA=grep -r BOYUT=stat YOL=pwd"));
    Serial.println(F("  GORUNTULE=cat KLASOR=mkdir YENIAD,TASI=mv KOPYALA=cp DOGRULA=fsck"));
    return;
  }
  lcd.clear(); lcd.print(F("Komut:help"));
  Serial.println(F("=== SoftArchX OS 3.2 ==="));
  Serial.println(F("Dosya : ls [-l]  cat  touch  stat  chmod +w|-w  rm [-rf]  rmdir  mv  cp"));
  Serial.println(F("        echo \"m\" > yol | >> yol    cat a > b | >> b    grep [-r] \"k\" [yol]"));
  Serial.println(F("        rm -rf * -y   (yol: /a/b  ../x  .)"));
  Serial.println(F("Klasor: mkdir  cd  pwd"));
  Serial.println(F("Satir modu: cat > yol | DUZENLE yol -> satirlari yazin, tek basina . ile bitirin"));
  Serial.println(F("Sistem: df free uname uptime history clear ping fsck sync set -x|+x mkfs -y"));
  Serial.println(F("        mount|umount  sysctl seriyanit|cache=1|0"));
  Serial.println(F("Donanim: insmod ad mesafe|servo|led|buton|analog pin [pin]  rmmod  lsmod"));
  Serial.println(F("        cat|echo|tail -f /dev/ad    pinler: 8-12, A0-A5"));
  Serial.println(F("Olcum : watch [-n sn] [-c adet] [-r] /dev/ad [>> yol]"));
  Serial.println(F("Cikti icin: sysctl seriyanit=1    Eski komutlar: help -eski"));
  Serial.print(F("Havuz bos: ")); Serial.print(havuzBos()); Serial.print(F("B / ")); Serial.print(HAVUZ_BOYUTU); Serial.println('B');
}

// ============================================================
//  KOMUT ISLEME
// ============================================================

int8_t adBul(const char *ad) {
  PGM_P p = AD_TABLO;
  for (uint8_t i = 0; i < sizeof(AD_ID); i++) {
    if (strcmp_P(ad, p) == 0) return pgm_read_byte(&AD_ID[i]);
    p += strlen_P(p) + 1;
  }
  return -1;
}

void komutIsle(char *girdi) {
  char *p = girdi;
  char *kom = kelime(&p);
  if (!*kom) return;
  strUpper(kom);
  int8_t k = adBul(kom);

  if (k == C_PING) { Serial.println(F("PONG SoftArchX 3.2")); return; }
  kayanIdx = -1;                                   // yeni komut kayan yaziyi keser
  if (bosRam() < 100) { bildirZ(F("RAM az!"), false); return; }

  char hedef[10];                                  // log icin ilk parametre
  { char *q = bosluksuz(p); uint8_t n = 0; while (*q && *q != ' ' && n < 9) hedef[n++] = *q++; hedef[n] = 0; }

  bool ok = true;
  switch (k) {
    case C_OLUSTUR:   ok = cmdOlustur(p, false); break;
    case C_TOUCH:     ok = cmdOlustur(p, true); break;
    case C_MKDIR:     ok = cmdMkdir(p); break;
    case C_SIL:       ok = cmdRm(p, 2); break;
    case C_RM:        ok = cmdRm(p, 0); break;
    case C_RMDIR:     ok = cmdRm(p, 1); break;
    case C_DUZENLE:   ok = cmdDuzenEkle(p, false); break;
    case C_EKLE:      ok = cmdDuzenEkle(p, true); break;
    case C_ECHO:      ok = cmdEcho(p); break;
    case C_CAT:       ok = cmdCat(p, false); break;
    case C_GORUNTULE: ok = cmdCat(p, true); break;
    case C_LS:        ok = cmdLs(p, 0); break;
    case C_LISTE:     ok = cmdLs(p, 1); break;
    case C_ARA:       ok = cmdGrep(p, 1); break;
    case C_GREP:      ok = cmdGrep(p, 0); break;
    case C_STAT:      ok = cmdStat(p); break;
    case C_TEMIZLE:   ok = cmdTemizle(p); break;
    case C_CD:        ok = cmdCd(p); break;
    case C_PWD:       ok = cmdPwd(); break;
    case C_YENIAD:    ok = cmdMv(p, 1); break;
    case C_TASI:      ok = cmdMv(p, 2); break;
    case C_MV:        ok = cmdMv(p, 0); break;
    case C_CP:        ok = cmdCp(p); break;
    case C_CHMOD:     ok = cmdChmod(p); break;
    case C_SISTEM:    ok = cmdSistem(); break;
    case C_DF:        ok = cmdDf(); break;
    case C_FREE:      ok = cmdFree(); break;
    case C_UNAME:     ok = cmdUname(); break;
    case C_UPTIME:    ok = cmdUptime(); break;
    case C_CLEAR:     lcd.clear(); return;
    case C_DEBUG:     debugMod = !debugMod; bildir(debugMod ? F("Debug:ACIK") : F("Debug:KAPALI"), true); break;
    case C_SET:       ok = cmdSet(p); break;
    case C_LOG:       ok = cmdLog(false); break;
    case C_HISTORY:   ok = cmdLog(true); break;
    case C_AYARLAR:   ok = cmdAyarlar(p); break;
    case C_MOUNT:     ok = kaliciAyarla(true); break;
    case C_UMOUNT:    ok = kaliciAyarla(false); break;
    case C_SYSCTL:    ok = cmdSysctl(p); break;
    case C_SIFIRLA:   ok = cmdSifirla(p); break;
    case C_MKFS:      ok = cmdMkfs(p); break;
    case C_FSCK:      ok = cmdFsck(); break;
    case C_DONANIM:   ok = cmdDonanim(p); break;
    case C_INSMOD:    ok = donEkle(p); break;
    case C_RMMOD:     ok = donSil(p); break;
    case C_LSMOD:     ok = donListe(); break;
    case C_OKU:       ok = cmdOku(p); break;
    case C_YAZ:       ok = cmdYaz(p); break;
    case C_IZLE:      ok = cmdIzle(p); break;
    case C_TAIL:      ok = cmdTail(p); break;
    case C_WATCH:     ok = cmdWatch(p); break;
    case C_SYNC:      ok = cmdSync(); break;
    case C_HELP:      cmdHelp(p); return;
    case C_YARDIM:    cmdHelp(strcpy_P(gbuf, PSTR("-eski"))); return;
    default:
      bildir(F("Komut HATA"), false);
      logEkle(kom, "", false);
      return;
  }
  // Satir moduna giren komut, mod bitince (duzenBitir) kaydedilir
  if (k != C_LOG && k != C_HISTORY && k != C_SIFIRLA && k != C_MKFS && duzenIdx < 0) logEkle(kom, hedef, ok);
}

// ============================================================
//  SETUP & LOOP
// ============================================================

void setup() {
  Serial.begin(9600);
  lcd.begin(16, 2);
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, LOW);

  memset(kayit, 0, sizeof(kayit));
  memset(don, 0, sizeof(don));
  memset(havuz, 0, sizeof(havuz));
  memset(logK, 0, sizeof(logK));
  curDir = KOK; komutUzunluk = 0; satirTasti = false;
  duzenIdx = -1; kayanIdx = -1;
  debugMod = false; kalici = false; seriYanit = false;
  eeDurum = EE_KAPALI; eeAtilan = 0;

  lcd.clear(); lcd.setCursor(0, 0); lcd.print(F("SoftArchX OS 3.2"));
  for (uint8_t i = 0; i < 4; i++) {
    lcd.setCursor(0, 1); lcd.print(F("Baslatiliyor"));
    for (uint8_t j = 0; j < i; j++) lcd.print('.');
    delay(600);
  }

  eepromYukle();

  if (kalici) {
    switch (eeDurum) {
      case EE_OK:
        bFmt(gbuf, sizeof(gbuf), PSTR("%u oge yuklendi"), kSay());
        lcdIkiFR(F("EEPROM:ACIK"), gbuf);
        break;
      case EE_YARIM:
        bFmt(gbuf, sizeof(gbuf), PSTR("%u oge kurtarildi"), kSay());
        lcdIkiFR(F("Yarim yazim!"), gbuf);
        Serial.println(F("UYARI: son yazim yarida kesilmis, saglam dosyalar kurtarildi"));
        break;
      case EE_BOZUK:
        bFmt(gbuf, sizeof(gbuf), PSTR("%u dosya atildi"), eeAtilan);
        lcdIkiFR(F("EEPROM BOZUK"), gbuf);
        Serial.println(F("UYARI: CRC hatali dosyalar yuklenmedi"));
        break;
      case EE_TABLO:
        lcdIkiFF(F("EEPROM BOZUK"), F("Tablo hatali"));
        Serial.println(F("UYARI: EEPROM tablosu bozuk, bos baslatildi"));
        break;
      default:
        lcdIkiFF(F("EEPROM:ACIK"), F("Veri yok"));
        break;
    }
    delay(1800);
  }
  lcd.clear(); lcd.print(F("Sistem Hazir"));
}

void loop() {
  while (Serial.available()) {
    char c = Serial.read();
    sonGirdi = millis();
    if (c == '\n' || c == '\r') {
      if (satirTasti) {                              // kesilmis satiri calistirmak tehlikeli
        satirTasti = false; komutUzunluk = 0;
        bildirZ(F("Satir cok uzun"), false);
      } else if (komutUzunluk > 0) {
        komutTampon[komutUzunluk] = 0;
        komutUzunluk = 0;
        if (duzenIdx >= 0) duzenGirdi(komutTampon); else komutIsle(komutTampon);
      }
    } else if (komutUzunluk < KOMUT_BUF - 1) {
      komutTampon[komutUzunluk++] = c;
    } else {
      satirTasti = true;
    }
  }
  if (duzenIdx >= 0 && millis() - sonGirdi > DUZEN_ZAMAN) duzenBitir();   // takili kalmasin
  otoSync();
  kayanGuncelle();
}
