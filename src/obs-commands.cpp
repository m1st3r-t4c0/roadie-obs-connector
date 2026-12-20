#include "obs-commands.hpp"
#include "obs-layout.hpp"
#include "obs-request.hpp"
#include "media-session.hpp"
#include "muffle-filter.hpp"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <graphics/vec4.h>
#include <QBuffer>
#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QStringList>
#include <QVector>
#include <cstring>

namespace {
constexpr int maxName = 256;
constexpr int maxText = 4000;
constexpr int maxSources = 400;
constexpr int maxScenesPerSource = 200;
constexpr int maxFilters = 400;
// 0.3.4: Roadie stores a screenshot at most 1920 wide (OBS_SCREENSHOT_WIDTH_MAX), and never tall
// enough to be a memory problem however thin the source is.
constexpr int minShotWidth = 16;
constexpr int maxShotWidth = 1920;
constexpr int maxShotHeight = 4096;

bool validName(const QString &name) { return !name.isEmpty() && name.size() <= maxName; }

QJsonObject failed(const char *code) { return QJsonObject{{"ok", false}, {"error", QString::fromLatin1(code)}}; }

QJsonObject done() { return QJsonObject{{"ok", true}}; }

// A scene by name, searched only in OBS's own scene list. The caller releases it.
obs_source_t *sceneByName(const QString &wanted)
{
  obs_source_t *found = nullptr;
  obs_frontend_source_list scenes = {};
  obs_frontend_get_scenes(&scenes);
  for (size_t i = 0; i < scenes.sources.num; ++i) {
    obs_source_t *scene = scenes.sources.array[i];
    if (QString::fromUtf8(obs_source_get_name(scene)) == wanted) {
      found = obs_source_get_ref(scene);
      break;
    }
  }
  obs_frontend_source_list_free(&scenes);
  return found;
}

QJsonObject setSceneItemVisible(const QJsonObject &command)
{
  const QString sceneName = command.value("scene").toString();
  const QString sourceName = command.value("source").toString();
  const QJsonValue visibleValue = command.value("visible");
  if (!validName(sceneName) || !validName(sourceName) || !visibleValue.isBool())
    return failed("bad-command");
  obs_source_t *sceneSource = sceneByName(sceneName);
  if (!sceneSource)
    return failed("no-such-scene");
  QJsonObject result = failed("no-such-source");
  obs_scene_t *scene = obs_scene_from_source(sceneSource);
  // Recursive, so a source inside a group in that scene is found too.
  obs_sceneitem_t *item = scene ? obs_scene_find_source_recursive(scene, sourceName.toUtf8().constData()) : nullptr;
  if (item) {
    const bool visible = visibleValue.toBool();
    obs_sceneitem_set_visible(item, visible);
    result = obs_sceneitem_visible(item) == visible ? done() : failed("not-applied");
  }
  obs_source_release(sceneSource);
  return result;
}

QJsonObject setText(const QJsonObject &command)
{
  const QString sourceName = command.value("source").toString();
  const QJsonValue textValue = command.value("text");
  if (!validName(sourceName) || !textValue.isString() || textValue.toString().size() > maxText)
    return failed("bad-command");
  obs_source_t *source = obs_get_source_by_name(sourceName.toUtf8().constData());
  if (!source)
    return failed("no-such-source");
  QJsonObject result;
  const QString kind = QString::fromUtf8(obs_source_get_unversioned_id(source));
  // 1.1.4: exeldro's Markdown source keeps its text in "text" too, and redraws when it changes.
  const bool markdown = kind == QLatin1String("markdown_source");
  if (kind != QLatin1String("text_gdiplus") && kind != QLatin1String("text_ft2_source") && !markdown) {
    result = failed("not-a-text-source");
  } else {
    obs_data_t *current = obs_source_get_settings(source);
    // A text source reading from a file shows the file, so text set here would never appear. A
    // Markdown source set to File (its "markdown_source" setting is 1) reloads the file over it.
    const bool fromFile = markdown ? obs_data_get_int(current, "markdown_source") == 1
                                   : obs_data_get_bool(current, "read_from_file") || obs_data_get_bool(current, "from_file");
    obs_data_release(current);
    if (fromFile) {
      result = failed("text-from-file");
    } else {
      const QByteArray text = textValue.toString().toUtf8();
      obs_data_t *change = obs_data_create();
      obs_data_set_string(change, "text", text.constData());
      obs_source_update(source, change);
      obs_data_release(change);
      obs_data_t *after = obs_source_get_settings(source);
      result = QByteArray(obs_data_get_string(after, "text")) == text ? done() : failed("not-applied");
      obs_data_release(after);
    }
  }
  obs_source_release(source);
  return result;
}

QJsonObject setMuted(const QJsonObject &command)
{
  const QString inputName = command.value("input").toString();
  const QJsonValue mutedValue = command.value("muted");
  if (!validName(inputName) || !mutedValue.isBool())
    return failed("bad-command");
  obs_source_t *source = obs_get_source_by_name(inputName.toUtf8().constData());
  if (!source)
    return failed("no-such-source");
  QJsonObject result;
  if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO)) {
    result = failed("not-an-audio-input");
  } else {
    const bool muted = mutedValue.toBool();
    obs_source_set_muted(source, muted);
    result = obs_source_muted(source) == muted ? done() : failed("not-applied");
  }
  obs_source_release(source);
  return result;
}

QJsonObject setFilterEnabled(const QJsonObject &command)
{
  const QString sourceName = command.value("source").toString();
  const QString filterName = command.value("filter").toString();
  const QJsonValue enabledValue = command.value("enabled");
  if (!validName(sourceName) || !validName(filterName) || !enabledValue.isBool())
    return failed("bad-command");
  // Scenes are public sources too, so a filter on a scene is found the same way.
  obs_source_t *source = obs_get_source_by_name(sourceName.toUtf8().constData());
  if (!source)
    return failed("no-such-source");
  QJsonObject result = failed("no-such-filter");
  obs_source_t *filter = obs_source_get_filter_by_name(source, filterName.toUtf8().constData());
  if (filter) {
    const bool enabled = enabledValue.toBool();
    obs_source_set_enabled(filter, enabled);
    result = obs_source_enabled(filter) == enabled ? done() : failed("not-applied");
    obs_source_release(filter);
  }
  obs_source_release(source);
  return result;
}

QJsonObject setScene(const QJsonObject &command)
{
  const QString wanted = command.value("scene").toString();
  if (!validName(wanted))
    return failed("no-such-scene");
  obs_source_t *scene = sceneByName(wanted);
  if (!scene)
    return failed("no-such-scene");
  obs_frontend_set_current_scene(scene);
  obs_source_release(scene);
  // The switch itself lands on OBS's next frame; Roadie confirms it from the scene OBS reports.
  return done();
}

// 0.3.4: one still of a source or scene, scaled to `width` with its shape kept — what obs-websocket's
// GetSourceScreenshot gives the Firebot connector. Rendered into a texture of its own, so nothing on
// the program or preview changes. The dock, not the plugin, sends the image to Roadie.
QJsonObject takeScreenshot(const QJsonObject &command)
{
  const QString sourceName = command.value("source").toString();
  const QString format = command.value("format").toString();
  const QJsonValue widthValue = command.value("width");
  const int width = widthValue.toInt(0);
  if (!validName(sourceName) || (format != QLatin1String("png") && format != QLatin1String("jpg")) ||
      !widthValue.isDouble() || width < minShotWidth || width > maxShotWidth)
    return failed("bad-command");
  // 1.1.2: taken whether or not OBS is streaming (t4c0, 2026-11-21). Only the OBS with the Roadie
  // plugin connected gets the command, so a second PC running OBS without it never takes one.
  obs_source_t *source = obs_get_source_by_name(sourceName.toUtf8().constData());
  if (!source)
    return failed("no-such-source");
  const uint32_t sourceWidth = obs_source_get_width(source);
  const uint32_t sourceHeight = obs_source_get_height(source);
  if (!(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO) || sourceWidth == 0 || sourceHeight == 0) {
    obs_source_release(source);
    return failed("no-picture");
  }
  const int height = qBound(1, static_cast<int>(static_cast<double>(width) * sourceHeight / sourceWidth + 0.5),
                            maxShotHeight);

  QImage image(width, height, QImage::Format_RGBA8888);
  bool rendered = false;
  obs_enter_graphics();
  gs_texrender_t *texrender = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
  gs_stagesurf_t *stage = gs_stagesurface_create(width, height, GS_RGBA);
  if (texrender && stage && gs_texrender_begin(texrender, width, height)) {
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
    gs_ortho(0.0f, static_cast<float>(sourceWidth), 0.0f, static_cast<float>(sourceHeight), -100.0f, 100.0f);
    gs_blend_state_push();
    gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
    obs_source_inc_showing(source);
    obs_source_video_render(source);
    obs_source_dec_showing(source);
    gs_blend_state_pop();
    gs_texrender_end(texrender);
    gs_stage_texture(stage, gs_texrender_get_texture(texrender));
    uint8_t *data = nullptr;
    uint32_t linesize = 0;
    if (gs_stagesurface_map(stage, &data, &linesize)) {
      const size_t row = static_cast<size_t>(image.bytesPerLine());
      for (int y = 0; y < height; ++y)
        std::memcpy(image.scanLine(y), data + static_cast<size_t>(y) * linesize, qMin<size_t>(row, linesize));
      gs_stagesurface_unmap(stage);
      rendered = true;
    }
  }
  if (stage)
    gs_stagesurface_destroy(stage);
  if (texrender)
    gs_texrender_destroy(texrender);
  obs_leave_graphics();
  obs_source_release(source);
  if (!rendered)
    return failed("not-rendered");

  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  const bool png = format == QLatin1String("png");
  // A JPEG has no transparency: flatten onto black, as OBS's own output would show it.
  const bool encoded = png ? image.save(&buffer, "PNG")
                           : image.convertToFormat(QImage::Format_RGB888).save(&buffer, "JPG", 85);
  if (!encoded || bytes.isEmpty())
    return failed("not-encoded");
  QJsonObject result = done();
  result["image"] = QString::fromLatin1(png ? "data:image/png;base64," : "data:image/jpeg;base64,") +
                    QString::fromLatin1(bytes.toBase64());
  return result;
}

// Collected while walking the scenes, in the order OBS lists them.
struct Inventory {
  QVector<QString> order;
  QHash<QString, QString> kinds;
  QHash<QString, QStringList> scenes;
  // OBS's own number for each place a source sits, by the scene or group holding it (0.3.1).
  QHash<QString, QJsonArray> items;
};

void note(Inventory &inv, obs_source_t *source, const QString &scene)
{
  const QString name = QString::fromUtf8(obs_source_get_name(source));
  if (!validName(name))
    return;
  if (!inv.kinds.contains(name)) {
    if (inv.order.size() >= maxSources)
      return;
    inv.order.append(name);
    const bool scenelike = obs_source_get_type(source) == OBS_SOURCE_TYPE_SCENE;
    inv.kinds.insert(name, scenelike ? QString() : QString::fromUtf8(obs_source_get_id(source)));
    inv.scenes.insert(name, QStringList());
  }
  QStringList &in = inv.scenes[name];
  if (!scene.isEmpty() && !in.contains(scene) && in.size() < maxScenesPerSource)
    in.append(scene);
}

struct Walk {
  Inventory *inv;
  QString scene;
  // The scene or group the items being walked sit in: what a Firebot effect names with a number.
  QString holder;
};

bool walkItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
  auto *walk = static_cast<Walk *>(param);
  obs_source_t *source = obs_sceneitem_get_source(item);
  note(*walk->inv, source, walk->scene);
  const QString name = QString::fromUtf8(obs_source_get_name(source));
  if (walk->inv->kinds.contains(name) && validName(walk->holder)) {
    QJsonArray &at = walk->inv->items[name];
    if (at.size() < maxScenesPerSource)
      at.append(QJsonObject{{"scene", walk->holder}, {"id", static_cast<qint64>(obs_sceneitem_get_id(item))}});
  }
  // A group's members belong to the scene the group is in, as the visibility command finds them;
  // their numbers are the group's own.
  if (obs_sceneitem_is_group(item)) {
    Walk inner{walk->inv, walk->scene, name};
    obs_sceneitem_group_enum_items(item, walkItem, &inner);
  }
  return true;
}
} // namespace

QJsonArray obsCommandCapabilities()
{
  QJsonArray list{QStringLiteral("set-scene"), QStringLiteral("set-source-visibility"),
                    QStringLiteral("set-text"), QStringLiteral("set-mute"), QStringLiteral("set-filter"),
                    QStringLiteral("take-screenshot"), QStringLiteral("get-layout"), QStringLiteral("obs-request"),
                    QStringLiteral("update-plugin"),
                    // 1.1.1: update-plugin takes `target`, so the dock's Update button works.
                    QStringLiteral("update-core"), QStringLiteral("revert-plugin"),
                    // 1.2.0 (obs-plugin.md §25.4): the dock can limit the connector when Roadie turned
                    // this version off.
                    QStringLiteral("limited-mode")};
  // 1.3.0 (music-trivia.md §5.2, §10.2): the music app through Windows' media controls (Windows
  // only, never listed on another OS), and the Roadie Muffle filter.
  if (MediaSession::supported())
    list.append(QStringLiteral("media-session"));
  list.append(QStringLiteral("muffle"));
  return list;
}

QJsonObject runObsCommand(const QJsonObject &command)
{
  const QString action = command.value("action").toString();
  if (action == QLatin1String("set-scene"))
    return setScene(command);
  if (action == QLatin1String("set-source-visibility"))
    return setSceneItemVisible(command);
  if (action == QLatin1String("set-text"))
    return setText(command);
  if (action == QLatin1String("set-mute"))
    return setMuted(command);
  if (action == QLatin1String("set-filter"))
    return setFilterEnabled(command);
  if (action == QLatin1String("take-screenshot"))
    return takeScreenshot(command);
  // 1.1.0: where every source in a scene sits. No scene means the one on air; any scene may be
  // named, on air or not (t4c0, 2026-11-07).
  if (action == QLatin1String("get-layout"))
    return obsSceneLayout(command.value("scene").toString(), 400);
  // 1.1.0: any obs-websocket request but the block list, so new OBS features need no new connector
  // (t4c0, 2026-11-08).
  if (action == QLatin1String("obs-request"))
    return runObsRequest(command);
  // 1.3.0: media-control and media-open answer later (signal-dock.cpp); these three answer now.
  if (action == QLatin1String("media-watch"))
    return MediaSession::watch(command);
  if (action == QLatin1String("muffle"))
    return Muffle::run(command);
  if (action == QLatin1String("muffle-reset"))
    return Muffle::reset();
  return failed("unknown-action");
}

QJsonObject obsInventory()
{
  Inventory inv;
  obs_frontend_source_list scenes = {};
  obs_frontend_get_scenes(&scenes);
  for (size_t i = 0; i < scenes.sources.num; ++i) {
    obs_source_t *sceneSource = scenes.sources.array[i];
    const QString sceneName = QString::fromUtf8(obs_source_get_name(sceneSource));
    Walk walk{&inv, sceneName, sceneName};
    if (obs_scene_t *scene = obs_scene_from_source(sceneSource))
      obs_scene_enum_items(scene, walkItem, &walk);
  }
  // Inputs in no scene still have audio and filters Roadie can reach.
  obs_enum_sources(
      [](void *param, obs_source_t *source) {
        note(*static_cast<Inventory *>(param), source, QString());
        return true;
      },
      &inv);

  QJsonArray sources;
  QJsonArray filters;
  const auto filtersOf = [&filters](obs_source_t *source) {
    obs_source_enum_filters(
        source,
        [](obs_source_t *parent, obs_source_t *child, void *param) {
          auto *list = static_cast<QJsonArray *>(param);
          if (list->size() >= maxFilters)
            return;
          const QString source = QString::fromUtf8(obs_source_get_name(parent));
          const QString filter = QString::fromUtf8(obs_source_get_name(child));
          if (validName(source) && validName(filter))
            list->append(QJsonObject{{"source", source}, {"filter", filter}});
        },
        &filters);
  };
  // Each scene's own filters, then every source's: a scene nested in another is read once.
  QStringList filtered;
  for (size_t i = 0; i < scenes.sources.num; ++i) {
    filtersOf(scenes.sources.array[i]);
    filtered.append(QString::fromUtf8(obs_source_get_name(scenes.sources.array[i])));
  }
  for (const QString &name : inv.order) {
    QJsonObject entry{{"name", name},
                      {"kind", inv.kinds.value(name)},
                      {"scenes", QJsonArray::fromStringList(inv.scenes.value(name))}};
    if (inv.items.contains(name))
      entry["items"] = inv.items.value(name);
    obs_source_t *source = obs_get_source_by_name(name.toUtf8().constData());
    if (source) {
      // A media source's length, when OBS has the file open (0.3.1): an imported video hides itself
      // once it has played. Unknown (0 or less) is left out.
      if (obs_source_get_output_flags(source) & OBS_SOURCE_CONTROLLABLE_MEDIA) {
        const int64_t ms = obs_source_media_get_duration(source);
        if (ms > 0)
          entry["durationMs"] = static_cast<qint64>(ms);
      }
      if (!filtered.contains(name))
        filtersOf(source);
      obs_source_release(source);
    }
    sources.append(entry);
  }
  obs_frontend_source_list_free(&scenes);
  return QJsonObject{{"sources", sources}, {"filters", filters}};
}
