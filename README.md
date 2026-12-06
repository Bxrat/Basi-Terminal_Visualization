# basi

![Linus Torvalds'ın bir fotoğrafı basi ile terminalde](media/linus_raw_fill.png)

*474x314 piksellik bir fotoğraf, 378x97 karakterlik Konsole penceresinde: klasik parlaklık rampası ve düz alan harf dolgusu (`r` ve `f` tuşları), truecolor. Alttaki durum çubuğu saniyede 30 kare, kare başına 0.55 ms gösteriyor.*

basi, resimleri, videoları, kamerayı ve masaüstü ekranını doğrudan terminalde, karakterlerle gösteren bir görüntüleyici. Grafik arayüzün olmadığı ya da çöktüğü, makineye yalnızca SSH veya konsol üzerinden ulaşabildiğiniz durumlar düşünülerek yazıldı.

Bu proje Samsun Üniversitesi YZM209 Sayısal Görüntü İşleme dersi için geliştiriliyor. Tam adı: *Sayısal Görüntü İşleme Teknikleriyle Terminal Ortamında Net ve Akıcı Karakter Tabanlı Görselleştirme Uygulaması*.

## Neden?

Terminalde görüntü gösteren araçların çoğu kareyi karakter ızgarasına küçültür ve her hücrenin ortalama parlaklığına göre bir karakter seçer. Bu yöntem hızlıdır ama kenarlar, nesne sınırları ve küçük yazılar bu küçültme sırasında kaybolur. basi bu dönüşümü bir görüntü işleme problemi olarak ele alır. Kare önce filtreleme, kenar bulma ve eşikleme gibi adımlardan geçer, sonra karakterlere çevrilir. Amaç, düşük çözünürlüklü bir karakter ızgarasında bile şekillerin seçilebilmesi.

Bir diğer hedef de her terminalde aynı görünmek. Varsayılan görünüm yalnızca standart ASCII karakterleri kullanır. Bu yüzden Linux konsolunda (TTY), SSH oturumunda ya da sıradan bir terminal penceresinde çıktı aynıdır.

## Nasıl çalışıyor?

Uygulama birlikte çalışan iki parçadan oluşur:

- **C çekirdeği (`core/`)**: Terminalin tek sahibi budur. Tuşları okur, kare zamanlamasını yönetir, durum çubuğunu çizer ve ekrana yalnızca değişen hücreleri yazar. Yalnızca standart C kütüphanesine (libc, libm) bağlıdır.
- **Python görüntü işleme işçisi (`vision/`)**: Kaynağı açar, kareyi terminal boyutuna sığdırır ve görüntü işleme adımlarını uygular. NumPy ve OpenCV kullanır. Terminale hiç dokunmaz.

Çekirdek, işçiyi kendi alt süreci olarak başlatır. Kareler iki süreç arasında paylaşımlı bellek üzerinden kopyalanmadan aktarılır. Küçük kontrol mesajları için ayrı bir soket kullanılır. Bu ayrım sayesinde arayüz hep akıcı kalır: görüntü işleme yavaşlasa bile tuşlar anında tepki verir. Kaynak yetişemezse arada kalan kareler atlanır.

Görüntü iki modda gösterilebilir:

- **art** (varsayılan): Her karakter hücresi 8x16 piksellik bir blok olarak incelenir. Kenar ve kontur geçen hücrelere bu yapıyı taşıyan çizgi karakterleri (`| / \ - _` gibi) yerleştirilir. Yumuşak geçişler ve düz alanlar ise parlaklığa göre seçilen ton karakterleriyle doldurulur. Bu kararlar ders konularına dayanır: medyan filtre, kontrast germe, Sobel ve Canny ile kenar bulma, Otsu eşikleme, şablon eşleme ve morfolojik işlemler.
- **photo**: Piksel tabanlı klasik gösterim. Varsayılan olarak yarım blok karakteri (`▀`) kullanır, bu yüzden Unicode destekleyen bir terminal ister.

Karşılaştırma için art modunda `r` tuşuna basarak klasik parlaklık ortalaması yöntemine (raw) geçebilirsiniz.

## Gereksinimler

- Linux (termios, signalfd, timerfd ve V4L2 kullanılıyor)
- C derleyicisi (gcc veya clang) ve `make`
- Python 3 (3.11 ile denendi) ve şu paketler: `numpy`, `opencv-python-headless`, `mss`
- İsteğe bağlı: video sesi için `ffplay` (genelde `ffmpeg` paketiyle gelir)

Terminal için UTF-8 ve truecolor önerilir, ama zorunlu değil. Renk desteği az olan terminallerde 256 renk, 16 renk ya da tek renk moduna geçilebilir.

## Kurulum

Depoyu indirin ve proje klasörüne girin:

```bash
git clone https://github.com/Bxrat/Basi-Terminal_Visualization.git
cd Basi-Terminal_Visualization
```

Python ortamını proje klasörünün içinde `.venv` adıyla kurun. basi işçiyi başlatırken önce bu klasöre bakar:

```bash
python3 -m venv .venv
.venv/bin/pip install numpy opencv-python-headless mss
```

Derleyip kurun:

```bash
make
make install
```

`make install`, programı `~/.local/bin/basi` olarak kopyalar. Bu klasör `PATH` içinde değilse ekleyin ya da başka bir yer seçmek için `make install PREFIX=/usr/local` gibi bir komut kullanın. Kaldırmak için `make uninstall` yeterli.

Bir noktaya dikkat edin: Derleme sırasında proje klasörünün yolu programın içine yazılır, çünkü Python kodu (`vision/`) oradan çalıştırılır. Klasörü başka bir yere taşırsanız `make install` komutunu yeniden çalıştırın ya da yolu `BASI_ROOT` ortam değişkeniyle verin.

## Kullanım

```bash
basi resim.jpg          # resim
basi video.mp4          # video, sonuna gelince başa sarar
basi cam                # /dev/video0 kamerası
basi cam:1              # /dev/video1 (ya da doğrudan: basi /dev/video1)
basi screen             # X11 masaüstü
basi screen:2           # ikinci ekran
basi                    # yerleşik test deseni
```

Kaynak türü dosya uzantısından değil, dosyanın içeriğinden anlaşılır. OpenCV'nin açabildiği her resim ve video biçimi çalışır.

### Seçenekler

| Seçenek | Ne yapar |
|---|---|
| `-m, --mode art\|photo` | Başlangıç modu (varsayılan: art) |
| `-c, --color true\|256\|16\|mono` | Renk modu (varsayılan: terminalden algılanır) |
| `-f, --fps N` | Hedef kare hızı, 1 ile 120 arası (varsayılan: 30) |
| `-e, --encoder half\|ascii` | photo modunun kodlayıcısı |
| `-a, --ascii` | Yalnız ASCII çıktı (UTF-8 olmayan seri konsollar için) |
| `--raw` | art modunu klasik parlaklık rampasıyla başlatır |
| `--fill` | art modunda düz alanları boş bırakır |
| `--classes` | art modunda hücre sınıflarını gösteren hata ayıklama görünümü |
| `--mute` | Videoyu sessiz başlatır |
| `--caps` | Algılanan terminal özelliklerini yazar ve çıkar |
| `--stats` | Çıkışta kare istatistiklerini yazar |

### Tuşlar

| Tuş | Ne yapar |
|---|---|
| `q`, `Esc`, `Ctrl+C` | Çıkış |
| `h`, `?` | Yardım panelini açar/kapatır |
| `boşluk` | Duraklat / devam et |
| `m` | art ve photo modları arasında geçiş |
| `r` | art: işleme hattı ile klasik parlaklık rampası (raw) arasında geçiş |
| `f` | art: düz alanları boşalt (raw modunda harf dolgusu) |
| `d` | art: hücre sınıfları görünümü |
| `e` | photo: sıradaki kodlayıcı |
| `c` | Sıradaki renk modu |
| `s` | Video sesini açar/kapatır |
| `+`, `-` | Hedef kare hızını değiştirir |
| `Ctrl+L` | Ekranı baştan çizer |
| `Ctrl+Z` | Kabuğa geçici olarak döner |

En alttaki durum çubuğu o anki kaynağı, modu, renk modunu, terminal boyutunu, gerçekleşen kare hızını, çekirdeğin kare başına harcadığı süreyi, kare başına terminale giden veriyi ve Python tarafının işleme süresini gösterir. Performansı izlemek için ayrı bir araca gerek kalmaz.

### Ses

Video sesi, `ffplay` kuruluysa ayrı bir süreçte çalınır ve görüntüyle senkron tutulur. Duraklatma, devam etme ve başa sarma sesi de etkiler. SSH üzerinden bağlandığınızda ses hiç başlatılmaz, çünkü ses uzaktaki makinenin hoparlöründen çıkardı. `ffplay` yoksa video sessiz oynar ve durum çubuğunda `no ffplay` yazar.

## Çıkış ve hata durumları

basi alternatif ekran tamponunda çalışır. Normal çıkışta, `Ctrl+C` ile, `SIGTERM` ile ya da bir çökme sonrasında terminal her zaman eski haline döner. Python tarafında bir hata olursa çekirdek terminali geri yükler ve hatanın nedenini yazar. Ayrıntılı kayıt `~/.local/state/basi/worker.log` dosyasındadır.

## Testler

`testbench/` klasöründeki betikler programı sahte bir terminalde (pty) çalıştırır ve ekranda görünen her karakteri ve rengi tek tek kontrol eder:

```bash
make && make debug                              # testler iki derlemeyi de kullanır
.venv/bin/python testbench/scenarios.py         # uçtan uca senaryolar (release)
.venv/bin/python testbench/scenarios.py debug   # aynı senaryolar, ASan + UBSan derlemesiyle
.venv/bin/python testbench/audio_check.py       # ses senkronu
.venv/bin/python testbench/bridge_harness.py    # Python tarafı, çekirdek olmadan
```

Test videoları ve resimleri boyutları yüzünden depoda yok. Testler `test_datas/classical.jpg` ve `test_datas/a.mp4` dosyalarını bekler; bunları kendi dosyalarınızla oluşturabilirsiniz.

## Proje yapısı

```
core/src/      C çekirdeği: terminal, olay döngüsü, çizim, renk, köprü, ses
vision/        Python işçisi: kaynaklar, ölçekleme, art motoru, sınıflandırıcı
testbench/     Uçtan uca testler ve yardımcı araçlar
Makefile       make, make debug, make install, make uninstall, make clean
```

## Bilinen sınırlar

- Ekran yakalama yalnızca X11 oturumunda çalışır. Wayland ve framebuffer desteklenmiyor.
- Kamera desteği V4L2 üzerinden. HDMI-USB görüntü yakalama kartları da aynı yoldan çalışıyor.
- Kameranın otomatik pozlaması loş ortamda kameranın kendi kare hızını düşürebilir.
- art modundaki işleme hattı büyük terminallerde (ör. 270x69) saniyede 15 kare civarında kalıyor. Klasik parlaklık rampası (raw) modu aynı boyutta 30 kareye ulaşıyor.
- Proje geliştirilmeye devam ediyor. Otomatik sahne uyarlama ve ilgi bölgesine yakınlaştırma (ROI) henüz eklenmedi.
