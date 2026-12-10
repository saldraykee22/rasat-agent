<p align="center">
  <img src="docs/img/banner-tr.jpg" alt="Rasat Agent — Windows XP ve sonrası için yapay zekâ ajanı" width="100%">
</p>

<p align="center">
  <img src="docs/img/logo.png" alt="Rasat Agent logosu" width="80">
</p>

<p align="center">
  <a href="README.md">English</a> · <b>Türkçe</b>
</p>

<p align="center">
  <img alt="Sürüm 0.1.1 beta" src="https://img.shields.io/badge/s%C3%BCr%C3%BCm-0.1.1--beta-e8b662">
  <img alt="Windows XP SP3 ve sonrası" src="https://img.shields.io/badge/Windows-XP%20SP3%2B-1f3a68">
  <img alt="Tek 1,5 MB dosya" src="https://img.shields.io/badge/boyut-1%2C5%20MB-2d6a4f">
  <img alt="Bağımlılık yok" src="https://img.shields.io/badge/ba%C4%9F%C4%B1ml%C4%B1l%C4%B1k-yok-2d6a4f">
  <img alt="MIT lisansı" src="https://img.shields.io/badge/lisans-MIT-555">
</p>

**Rasat**, modern araçların geride bıraktığı Windows makineleri için kendi kendine
yeten bir yapay zekâ ajanıdır. Statik bağlanmış tek bir `rasat.exe`; sohbet komut
satırını, yerel Win32 penceresini, yerel araçları ve kalıcı hafızayı Windows XP SP3'ten
Windows 11'e kadar her sistemde kurulum, çalışma zamanı ya da ek DLL gerektirmeden
sunar.

Yerleşik 20 model sağlayıcısıyla (OpenAI uyumlu ve Anthropic Messages API'leri)
konuşur, kendi TLS yığınını taşır ve hafıza, beceri ve oturumları Nous Research'ün
**Hermes Agent** dosya biçimlerinde saklar; mevcut bir Hermes ev klasörü doğrudan
kullanılabilir.

> **Durum:** `v0.1.1-beta`. Arayüz **Türkçe ve İngilizce**; varsayılan olarak Windows'un
> görüntüleme dilini izler. Bkz. [Bilinen sınırlar](#bilinen-sınırlar).

## İçindekiler

- [Öne çıkanlar](#öne-çıkanlar)
- [İndirme ve doğrulama](#indirme)
- [Hızlı başlangıç](#hızlı-başlangıç)
- [Kullanım](#kullanım)
- [Sağlayıcılar](#sağlayıcılar)
- [Dil](#dil)
- [Hafıza ve beceriler](#hafıza-ve-beceriler)
- [Güvenlik modeli](#güvenlik-modeli)
- [Bilinen sınırlar](#bilinen-sınırlar)
- [Kaynaktan derleme](#kaynaktan-derleme)
- [Atıf ve lisans](#atıf-ve-lisans)

## Öne çıkanlar

| | |
| --- | --- |
| **Başkalarının çalışmadığı yerde çalışır** | Windows XP SP3 ve sonrası; Windows 2000 SP4 deneysel. Her derleme, Vista sonrası bir API sızarsa başarısız olan bir import denetiminden geçer. |
| **Tek dosya** | Yaklaşık 1,5 MB, yalnız sistemin MSVCRT'sine statik bağlı. Bir klasöre kopyalayın, çalıştırın. |
| **Komut satırı ve arayüz** | `chat`, tek seferlik `ask` / `run` ve sohbet dökümü, durdurma düğmesi, satır içi onay paneli, `/` komut önerileri, düşünme düzeyi seçimi ve dosya ekleme (Ctrl+O ya da sürükle-bırak) içeren yerel pencere. |
| **Gerçek araçlar** | `terminal` (`cmd.exe` üzerinden, Job Object içinde), `read_file`, `write_file`, `list_dir`, `memory`, `skills_list`, `skill_view`. |
| **Kontrol sizde** | Riskli araç çağrıları açık bir "evet" bekler. Belirsiz cevap, boş satır ve kapanan giriş her zaman "hayır" sayılır. |
| **Sırlar loglara girmez** | Oturum kayıtları diske yazılmadan önce yapısal bir maskeleyiciden geçer: etkin anahtar, kimlik başlıkları, URL parolaları ve `.env` tarzı atamalar gizlenir. |
| **Kendi TLS'i** | Gömülü kök sertifikalarla BearSSL TLS 1.2; sistemin TLS'i çoktan eskimiş makinelerde bile HTTPS çalışır. |
| **Hermes uyumlu** | `memories/MEMORY.md`, `memories/USER.md`, `skills/<ad>/SKILL.md`, `SOUL.md`, `config.yaml`, `sessions/<id>.jsonl` ve pakette 24 hazır Hermes becerisi. |

<a name="indirme"></a>

<p align="center">
  <img src="docs/img/screenshot-tr.png" alt="Windows XP SP3 üzerinde Rasat Agent penceresi" width="720"><br>
  <sub>Windows XP SP3 üzerinde pencere arayüzü (önizleme kipi, ağsız).</sub>
</p>

## İndirme ve doğrulama

[Releases](../../releases) sayfasından `rasat-v0.1.1-beta-win32.zip` ve
`SHA256SUMS.txt` dosyalarını indirin. Hem arşivi hem exe'yi Windows'la gelen araçla
doğrulayın:

```bat
certutil -hashfile rasat-v0.1.1-beta-win32.zip SHA256
certutil -hashfile rasat.exe SHA256
```

İki değer de `SHA256SUMS.txt` içindeki satırlarla aynı olmalıdır.

Paket `rasat.exe`, hazır `skills\` klasörü, `README.md`, `LICENSE` ve `NOTICE.md`
içerir. `C:\rasat\` gibi yerel bir klasöre açın (ağ paylaşımına değil).

## Hızlı başlangıç

1. **Başlatın.** `rasat.exe`'ye çift tıklayın. İlk açılışta kurulum penceresi
   sağlayıcı, model ve API anahtarını sorar ve ev klasöründeki `.env` dosyasına yazar.
   Konsolu mu tercih ediyorsunuz? Anahtarı ortam değişkeni olarak verin:

   ```bat
   set OPENCODE_GO_API_KEY=sk-...
   ```

2. **Bağlantıyı anahtar kullanmadan sınayın** (DNS, TCP, TLS ve HTTP dört aşamada;
   burada HTTP `401` görmek TLS'in çalıştığı anlamına gelir):

   ```bat
   rasat.exe --test net
   ```

3. **Bir şey sorun:**

   ```bat
   rasat.exe ask "Bu makinede hangi Windows sürümü var?"
   rasat.exe chat
   ```

## Kullanım

### Komutlar

| Komut | Ne yapar |
| --- | --- |
| `rasat.exe` / `rasat.exe gui` | Pencere arayüzünü açar |
| `rasat.exe chat [--yolo] [--effort <düzey>]` | Konsolda etkileşimli sohbet |
| `rasat.exe ask "<soru>"` | Bir kez sorar, cevabı yazar, çıkar |
| `rasat.exe run [--yolo] [--effort <düzey>] "<görev>"` | Araçlarla tek görev çalıştırır, bitince çıkar |
| `rasat.exe models [--provider <id>] [--yenile]` | Sağlayıcının modellerini listeler (`--yenile` önbelleği tazeler) |
| `rasat.exe skills sync` / `skills list` | Hazır becerileri kurar ya da önizler |
| `rasat.exe --test net` | Katmanlı ağ teşhisi, anahtar gerekmez |
| `rasat.exe --version` / `--help` | Sürüm / kullanım |
| `rasat.exe --lang en\|tr <komut>` | Bu açılış için arayüz dili |

`ask`, `chat` ve `run` yalnız o oturum için `--provider <id>` ve `--model <ad>`, ev
klasörünü seçmek için `--home <dizin>` alır. `--effort` değerleri: `none`, `low`,
`medium`, `high`, `max`; düşünme desteklemeyen modeller bu bayrağı istek gönderilmeden
reddeder.

### Sohbet komutları

Pencerede `/` yazınca öneriler çıkar; `Tab` ya da `Enter` tamamlar.

| Komut | |
| --- | --- |
| `/yardım` (`/help`) | Komutları listeler |
| `/yeni` (`/new`) | Yeni oturum başlatır |
| `/dur` (`/stop`) | Süren turu durdurur (konsolda Ctrl+C) |
| `/model [ad]` | Bu oturumun modelini gösterir ya da değiştirir |
| `/provider [id]` | Sağlayıcıyı gösterir ya da değiştirir |
| `/effort [düzey]` | Düşünme düzeyini gösterir ya da ayarlar |
| `/hafıza` (`/memory`) | Hafıza kullanımı ve önizleme |
| `/yolo on\|off\|status` | Onay modu |
| `/cwd [yol]` | Araçların çalıştığı klasörü gösterir ya da ayarlar |
| `/devam [n\|kimlik]` (`/resume`) | Eski oturumu yeniden açar (konsol); argümansız kayıtlı oturumları listeler |
| `/test` | Model bağlantısını sınar |
| `/çıkış` (`/exit`) | Çıkar (yalnız konsol) |

### Onaylar

Bir araç onay istediğinde Rasat Türkçe arayüzde `[e]vet / [o]turum boyunca / [h]ayır`
gösterir. Harfi ya da sözcüğün tamamını yazın (İngilizce cevaplar `y`/`yes`, `s`/`session`,
`n`/`no` her iki dilde de geçerlidir):

| Giriş | Anlamı |
| --- | --- |
| `e` / `evet` | Bu çağrıya bir kez izin |
| `o` / `oturum` | Oturum boyunca izin: aynı komut, aynı dosya yolu ya da aynı hafıza işlemi için |
| `h` / `hayır` | Ret |

Başka her giriş yeniden sorar. Boş satır "evet" değildir; kapanan giriş (EOF) çağrıyı
iptal eder; tekrarlanan geçersiz giriş retle biter. **YOLO** modu (`--yolo`,
`/yolo on` ya da `config.yaml` içinde `approvals.mode: yolo`) soruyu atlar.

## Sağlayıcılar

Varsayılan: **OpenCode Go**, `deepseek-v4.1-flash`. Yerleşik sağlayıcılar:

OpenCode Go · OpenCode Zen · OpenRouter · DeepSeek · Anthropic · OpenAI · xAI ·
Google Gemini · Kimi / Moonshot · Z.AI / GLM · MiniMax · Mistral AI · Groq · Together AI ·
Fireworks AI · DeepInfra · NovitaAI · NVIDIA NIM · Hugging Face · Ollama Cloud

Her sağlayıcı kendi anahtar değişkenini okur (ör. `OPENCODE_GO_API_KEY`,
`OPENROUTER_API_KEY`, `DEEPSEEK_API_KEY`; OpenCode Go için `OPENCODE_API_KEY` de kabul
edilir). Başka herhangi bir OpenAI uyumlu uç `RASAT_BASE_URL` ile kullanılabilir.

| Ayar | Nerede | Varsayılan |
| --- | --- | --- |
| Sağlayıcı | `RASAT_PROVIDER`, `--provider`, `/provider` | `opencode-go` |
| API anahtarı | sağlayıcının anahtar değişkeni, ortamda ya da `.env`'de | — |
| Temel URL | `RASAT_BASE_URL` ya da `config.yaml` içinde `base_url` | sağlayıcı varsayılanı |
| Model | `RASAT_MODEL`, `--model`, `/model` ya da `config.yaml` içinde `model` | sağlayıcı varsayılanı |
| Onay modu | `RASAT_APPROVAL_MODE` ya da `config.yaml` içinde `approvals.mode` | `manual` |

Öncelik: ortam › `.env` › `config.yaml` › varsayılan. API anahtarı hiçbir zaman
`config.yaml`'dan okunmaz. Ayrıntılı başvuru (İngilizce):
[docs/configuration.md](docs/configuration.md).

## Dil

Arayüz Türkçe ve İngilizce kullanılabilir. Rasat dili şu sırayla seçer:

1. komut satırında `--lang en|tr`,
2. `RASAT_LANG` ortam değişkeni,
3. ev klasöründeki `.env` içinde `RASAT_LANG`,
4. `config.yaml` içinde `language: en|tr`,
5. Windows görüntüleme dili (Türkçe Windows → Türkçe, diğerleri → İngilizce).

Pencerede **Ayarlar** içindeki dil seçimi tercihinizi `.env` dosyasına kaydeder. Sohbet
komutları ve onay cevapları, hangi dil etkin olursa olsun iki dilde de kabul edilir.

## Hafıza ve beceriler

Rasat'ın tuttuğu her şey tek bir **ev klasöründe** durur ve tek kuralla seçilir:
`--home <dizin>` › `RASAT_HOME` › `rasat.exe`'nin yanı.

```text
<ev>\.env, config.yaml, SOUL.md, ca.pem    isteğe bağlı ayarlar
<ev>\memories\MEMORY.md, USER.md           kalıcı hafıza, her turda isteme eklenir
<ev>\skills\<ad>\SKILL.md                  beceriler
<ev>\sessions\<id>.jsonl                   oturum başına bir kayıt (maskelenmiş)
<ev>\models_cache.json                     model listesi önbelleği (sağlayıcı başına 24 saat)
```

Hafıza düzenlemeleri bir karakter bütçesi içinde toplu uygulanır (varsayılan: ajan
notları için 2.200, kullanıcı profili için 1.375 karakter); bütçeyi aşan yazma, modelin
yeniden deneyebilmesi için mevcut içerikle birlikte reddedilir.

Paket, Hermes Agent v0.23.6'dan (MIT, Nous Research) değiştirilmeden alınmış **24
beceri** içerir; yalnız Rasat'ın araçlarıyla çalışanlar seçildi. Açılışta
`<ev>\skills\` altına eşitlenir; kendi becerileriniz ve hazır becerilerde yaptığınız
değişiklikler asla ezilmez. Beceri başına SHA256 özetli liste:
[skills/BUNDLED.md](skills/BUNDLED.md).

## Güvenlik modeli

- **API anahtarı Rasat'ın kaydettiği hiçbir şeye girmez:** yalnız ortamda ya da ev
  klasörünün `.env` dosyasında durur; loga, oturuma, sohbet dökümüne ve pencere
  başlığına yazılmaz, kaydedildikten sonra bir daha gösterilmez.
- **Oturum kayıtları yazılırken maskelenir:** etkin anahtarın her geçtiği yer,
  `Authorization` / `Cookie` / `X-Api-Key` türü başlıklar, yaygın gizli ad kalıpları
  (`*_API_KEY`, `*_TOKEN`, `*_SECRET`, `*_PASSWORD`, …), URL parolaları ve `.env` tarzı
  atamalar. Maskeleyici, her sürümün geçmek zorunda olduğu bir gerileme derlemiyle
  korunur.
- **Normal modda** bir komut yalnız temiz ayrıştırılıyorsa, her parçası bilinen güvenli
  bir komutla başlıyorsa ve yönlendirme ya da değişken açılımı yoksa kendiliğinden
  onaylanır. Geri kalan her şey sorulur.
- **YOLO soruyu kaldırır, riski kaldırmaz.** Tehlikeli komut engel listesi en iyi
  çabadır, korumalı alan (sandbox) değildir. Rasat'ı modele vermeye razı olduğunuz
  yetkilerle çalıştırın ve erişebildiği her şeyin yedeğini tutun.
- Ayar ve durum dosyaları yalnız ev klasöründe junction, symlink ve UNC önekinden
  arınmış yollardan okunur.

## Bilinen sınırlar

- Aynı anda tek sohbet. Eski oturumlar pencerenin oturum listesinden ya da konsolda
  `/devam` (`/resume`) ile yeniden açılabilir.
- Yalnız API anahtarıyla kimlik doğrulama: OAuth girişi, MCP sunucusu ve otomatik
  güncelleme yok.
- YOLO güvenlik ağı bir engel listesidir, yalıtım değildir.
- `read_file` ve `list_dir` (YOLO dışında) yalnız hassas adlarda (`.env*`, anahtarlar,
  `credentials*`, `secrets*`, Rasat'ın `config.yaml` ve oturumları) ve çalışma klasörü
  dışındaki yollarda onay ister; çalışma klasörü içindeki diğer okumalar sorusuzdur.
  Denetim yolları metin olarak karşılaştırır, junction çözmez.
- Windows 2000 desteği deneyseldir, haber verilmeden bozulabilir.

## Kaynaktan derleme

MinGW-w64 i686 (win32 iş parçacığı, MSVCRT; niXman mingw-builds GCC 16.2.0 ile
sınandı) ve Bash gerekir.

```bash
bash tools/build.sh       # build/rasat.exe + zorunlu Windows XP import denetimi
bash tests/run_all.sh     # çevrimdışı test paketi, ağ ya da API anahtarı gerekmez
bash tools/release.sh     # sürüm zip'i + dist/SHA256SUMS.txt
```

Ayrıntılar, test kancaları ve XP / Windows 2000 doğrulama süreci (İngilizce):
[docs/building.md](docs/building.md). Her sürüm Windows XP SP3 ve Windows 2000 SP4 sanal
makinelerinde elle başlatılarak denenir. Sürüm geçmişi:
[docs/CHANGELOG.md](docs/CHANGELOG.md).

## Atıf ve lisans

- Dosya biçimleri ve araç davranışı Nous Research'ün **Hermes Agent**'ı (MIT) ile
  uyumludur. Hermes kaynak kodu içerilmez; hazır beceriler özgün `author` ve `license`
  alanlarını korur.
- Eski Windows'ta TLS yaklaşımı (sertifika saati geri dönüşü dahil) Felix Rieseberg'in
  **relic** projesinden (MIT) esinlenmiştir. relic kaynak kodu içerilmez.
- **BearSSL** (Thomas Pornin), **cJSON** (Dave Gamble ve katkıda bulunanlar) ve gömülü
  kök sertifikalar [NOTICE.md](NOTICE.md) dosyasında listelenir.

Rasat Agent [MIT Lisansı](LICENSE) ile yayımlanır.
