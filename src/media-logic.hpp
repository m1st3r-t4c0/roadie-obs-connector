#pragma once
// 1.3.0 (roadie docs/specs/music-trivia.md §5.2): the media session's rules, with no OBS or Windows
// in them, so tests/media-muffle can check them: the media-open allowlist, the track key, and the
// `media` object roadie:obs-state carries.
#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QUrl>
#include <QVector>
#include <cstdint>

namespace MediaLogic {

constexpr int maxApps = 20;
constexpr int maxField = 300;
constexpr int maxAppId = 256;
constexpr int maxArtChars = 40000;
constexpr int maxArtSide = 256;
constexpr int maxUrl = 2048;

// One app reporting to Windows' media controls now.
struct App {
  QString id;   // its AppUserModelId
  QString name; // its display name, or the id when Windows has none
};

// What the watched app reports, read on the media thread.
struct Snapshot {
  QVector<App> apps;
  QString app; // empty: none chosen
  QString status = QStringLiteral("none");
  QString title, artist, album;
  bool hasPosition = false;
  int64_t positionMs = 0;
  bool hasDuration = false;
  int64_t durationMs = 0;
  int64_t at = 0;
  QString trackKey; // empty: no track
  QString art;      // the current track's cover as a data URL, empty until read
};

inline QString field(const QString &value) { return value.left(maxField); }

inline QJsonValue orNull(const QString &value)
{
  return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value);
}

// 16 hex characters of FNV-1a 64 over app|title|artist|album, as UTF-8. Empty with no title.
inline QString trackKey(const QString &app, const QString &title, const QString &artist, const QString &album)
{
  if (title.isEmpty())
    return QString();
  const QByteArray bytes = (app + QLatin1Char('|') + title + QLatin1Char('|') + artist + QLatin1Char('|') + album).toUtf8();
  uint64_t hash = 14695981039346656037ull;
  for (const char c : bytes) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 1099511628211ull;
  }
  return QStringLiteral("%1").arg(static_cast<qulonglong>(hash), 16, 16, QLatin1Char('0'));
}

// media-open: only a Spotify URI or an https link to one of four music sites. The answer is the
// link to open, normalized; empty means not allowed.
inline QString allowedOpenUrl(const QString &input)
{
  if (input.isEmpty() || input.size() > maxUrl)
    return QString();
  for (const QChar c : input)
    if (c.unicode() <= 0x20 || c.unicode() == 0x7f || c.unicode() > 0x7e)
      return QString();
  if (input.startsWith(QLatin1String("spotify:"))) {
    const QString rest = input.mid(8);
    if (rest.isEmpty())
      return QString();
    for (const QChar c : rest)
      if (!(c.isLetterOrNumber() || c == QLatin1Char(':') || c == QLatin1Char('_') || c == QLatin1Char('-') ||
            c == QLatin1Char('.')))
        return QString();
    return input;
  }
  const QUrl url(input, QUrl::StrictMode);
  if (!url.isValid() || url.scheme() != QLatin1String("https") || !url.userInfo().isEmpty() ||
      (url.port() != -1 && url.port() != 443))
    return QString();
  static const char *const hosts[] = {"open.spotify.com", "music.apple.com", "music.youtube.com", "www.youtube.com"};
  const QString host = url.host();
  bool known = false;
  for (const char *each : hosts)
    known = known || host == QLatin1String(each);
  if (!known || !url.path().startsWith(QLatin1Char('/')))
    return QString();
  // What the link handler gets is rebuilt from the parts that were checked.
  QUrl clean;
  clean.setScheme(QStringLiteral("https"));
  clean.setHost(host);
  clean.setPath(url.path(QUrl::FullyEncoded), QUrl::TolerantMode);
  if (url.hasQuery())
    clean.setQuery(url.query(QUrl::FullyEncoded), QUrl::TolerantMode);
  if (url.hasFragment())
    clean.setFragment(url.fragment(QUrl::FullyEncoded), QUrl::TolerantMode);
  return clean.toString(QUrl::FullyEncoded);
}

// The cover as a JPEG data URL: at most maxArtSide on its longer side and maxArtChars long, made
// smaller or plainer until it fits. Empty when the bytes are no picture or nothing fits.
inline QString encodeArt(const QByteArray &bytes)
{
  QImage image;
  if (bytes.isEmpty() || !image.loadFromData(bytes) || image.isNull())
    return QString();
  for (const int side : {maxArtSide, 192, 128, 96}) {
    QImage scaled = image.width() > side || image.height() > side
                        ? image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                        : image;
    // A JPEG has no transparency: flatten onto black.
    scaled = scaled.convertToFormat(QImage::Format_RGB888);
    for (const int quality : {85, 70, 55, 40}) {
      QByteArray jpeg;
      QBuffer buffer(&jpeg);
      buffer.open(QIODevice::WriteOnly);
      if (!scaled.save(&buffer, "JPG", quality) || jpeg.isEmpty())
        return QString();
      const QString url = QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(jpeg.toBase64());
      if (url.size() <= maxArtChars)
        return url;
    }
  }
  return QString();
}

// The `media` object for roadie:obs-state. `withArt` is true only for the first state a page gets
// after the track changed; the art is left out when it would pass maxArtChars.
inline QJsonObject mediaJson(const Snapshot &s, bool withArt)
{
  QJsonArray apps;
  for (const App &app : s.apps) {
    if (apps.size() >= maxApps)
      break;
    if (app.id.isEmpty() || app.id.size() > maxAppId)
      continue;
    apps.append(QJsonObject{{"id", app.id}, {"name", field(app.name.isEmpty() ? app.id : app.name)}});
  }
  const bool reporting = !s.app.isEmpty() && s.status != QLatin1String("none");
  QJsonObject media{{"apps", apps},
                    {"app", orNull(s.app)},
                    {"status", s.app.isEmpty() ? QStringLiteral("none") : s.status},
                    {"title", reporting ? orNull(field(s.title)) : QJsonValue()},
                    {"artist", reporting ? orNull(field(s.artist)) : QJsonValue()},
                    {"album", reporting ? orNull(field(s.album)) : QJsonValue()},
                    {"positionMs", reporting && s.hasPosition ? QJsonValue(static_cast<double>(s.positionMs)) : QJsonValue()},
                    {"durationMs", reporting && s.hasDuration ? QJsonValue(static_cast<double>(s.durationMs)) : QJsonValue()},
                    {"at", static_cast<double>(s.at)},
                    {"trackKey", reporting ? orNull(s.trackKey) : QJsonValue()},
                    {"art", QJsonValue()}};
  if (withArt && reporting && !s.trackKey.isEmpty() && !s.art.isEmpty() && s.art.size() <= maxArtChars &&
      s.art.startsWith(QLatin1String("data:image/jpeg;base64,")))
    media["art"] = s.art;
  return media;
}

// The `muffle` object: every Roadie Muffle filter, by source and filter name.
struct MuffleFilter {
  QString source;
  QString filter;
};

inline QJsonObject muffleJson(const QVector<MuffleFilter> &filters, int max = 400)
{
  QJsonArray list;
  for (const MuffleFilter &each : filters) {
    if (list.size() >= max)
      break;
    if (each.source.isEmpty() || each.filter.isEmpty() || each.source.size() > 256 || each.filter.size() > 256)
      continue;
    list.append(QJsonObject{{"source", each.source}, {"filter", each.filter}});
  }
  return QJsonObject{{"filters", list}};
}

} // namespace MediaLogic
