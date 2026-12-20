#include "muffle-filter.hpp"
#include "muffle-logic.hpp"
#include "media-logic.hpp"
#include "fault-fence.hpp"
#include <obs-module.h>
#include <util/platform.h>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace {
constexpr const char *filterId = "roadie_muffle_filter";

struct Instance {
  obs_source_t *context = nullptr;
  // The move Roadie asked for. Written on the UI thread, read once per audio block.
  std::mutex rampLock;
  MuffleLogic::Ramp ramp;
  // Audio thread only.
  MuffleLogic::Chain chain;
};

std::mutex registryLock;
std::vector<Instance *> instances;

const char *filterName(void *) { return "Roadie Muffle"; }

void *filterCreate(obs_data_t *, obs_source_t *source)
{
  auto *instance = new Instance;
  instance->context = source;
  std::lock_guard<std::mutex> hold(registryLock);
  instances.push_back(instance);
  return instance;
}

void filterDestroy(void *data)
{
  auto *instance = static_cast<Instance *>(data);
  {
    std::lock_guard<std::mutex> hold(registryLock);
    instances.erase(std::remove(instances.begin(), instances.end(), instance), instances.end());
  }
  delete instance;
}

void filterBlock(Instance *instance, obs_audio_data *audio)
{
  MuffleLogic::Ramp ramp;
  {
    std::lock_guard<std::mutex> hold(instance->rampLock);
    ramp = instance->ramp;
  }
  const uint64_t now = os_gettime_ns();
  audio_t *output = obs_get_audio();
  const double sampleRate = output ? static_cast<double>(audio_output_get_sample_rate(output)) : 48000.0;
  const int channels = output ? static_cast<int>(audio_output_get_channels(output)) : 2;
  float *planes[MuffleLogic::maxChannels] = {};
  const int count = std::min(channels, std::min(MuffleLogic::maxChannels, static_cast<int>(MAX_AV_PLANES)));
  for (int ch = 0; ch < count; ++ch)
    planes[ch] = reinterpret_cast<float *>(audio->data[ch]);
  instance->chain.process(planes, count, audio->frames, sampleRate > 0 ? sampleRate : 48000.0, ramp.lowAt(now),
                          ramp.highAt(now));
}

// §25.3: inside the fault fence like every other entry from OBS. A fenced-off connector passes the
// audio through untouched.
obs_audio_data *filterAudio(void *data, obs_audio_data *audio)
{
  auto *instance = static_cast<Instance *>(data);
  if (instance && audio && audio->frames > 0)
    Fence::guard("Muffle::filterAudio", [instance, audio] { filterBlock(instance, audio); });
  return audio;
}

obs_properties_t *filterProperties(void *)
{
  obs_properties_t *props = obs_properties_create();
  obs_properties_add_text(props, "roadie_muffle_info",
                          "Roadie moves this filter during Music Trivia: it muffles the music while chat "
                          "guesses, and opens up over the song. Nothing to set here. At rest it lets the "
                          "audio through unchanged.",
                          OBS_TEXT_INFO);
  return props;
}

void noteFilters(obs_source_t *parent, QVector<MediaLogic::MuffleFilter> &out)
{
  obs_source_enum_filters(
      parent,
      [](obs_source_t *owner, obs_source_t *child, void *param) {
        if (std::strcmp(obs_source_get_unversioned_id(child), filterId) != 0)
          return;
        static_cast<QVector<MediaLogic::MuffleFilter> *>(param)->append(
            {QString::fromUtf8(obs_source_get_name(owner)), QString::fromUtf8(obs_source_get_name(child))});
      },
      &out);
}

bool validHz(const QJsonValue &value) { return value.isDouble() && std::isfinite(value.toDouble()); }

QJsonObject failed(const char *code) { return QJsonObject{{"ok", false}, {"error", QString::fromLatin1(code)}}; }
} // namespace

namespace Muffle {

void registerFilter()
{
  obs_source_info info = {};
  info.id = filterId;
  info.type = OBS_SOURCE_TYPE_FILTER;
  info.output_flags = OBS_SOURCE_AUDIO;
  info.get_name = filterName;
  info.create = filterCreate;
  info.destroy = filterDestroy;
  info.filter_audio = filterAudio;
  info.get_properties = filterProperties;
  obs_register_source(&info);
}

QJsonObject run(const QJsonObject &command)
{
  const QJsonValue duration = command.value("durationMs");
  if (!validHz(command.value("lowFrom")) || !validHz(command.value("lowTo")) || !validHz(command.value("highFrom")) ||
      !validHz(command.value("highTo")) || !duration.isDouble() || duration.toDouble() < 0 ||
      duration.toDouble() > static_cast<double>(MuffleLogic::maxDurationMs))
    return failed("bad-command");
  MuffleLogic::Ramp ramp;
  ramp.lowFrom = MuffleLogic::clampHz(command.value("lowFrom").toDouble());
  ramp.lowTo = MuffleLogic::clampHz(command.value("lowTo").toDouble());
  ramp.highFrom = MuffleLogic::clampHz(command.value("highFrom").toDouble());
  ramp.highTo = MuffleLogic::clampHz(command.value("highTo").toDouble());
  ramp.durationMs = duration.toDouble();
  ramp.startNs = os_gettime_ns();
  std::lock_guard<std::mutex> hold(registryLock);
  if (instances.empty())
    return failed("no-filter");
  for (Instance *instance : instances) {
    std::lock_guard<std::mutex> holdRamp(instance->rampLock);
    instance->ramp = ramp;
  }
  return QJsonObject{{"ok", true}, {"filters", static_cast<int>(instances.size())}};
}

QJsonObject reset()
{
  std::lock_guard<std::mutex> hold(registryLock);
  for (Instance *instance : instances) {
    std::lock_guard<std::mutex> holdRamp(instance->rampLock);
    instance->ramp = MuffleLogic::Ramp{};
  }
  return QJsonObject{{"ok", true}};
}

QJsonObject stateJson()
{
  QVector<MediaLogic::MuffleFilter> found;
  auto each = [](void *param, obs_source_t *source) {
    noteFilters(source, *static_cast<QVector<MediaLogic::MuffleFilter> *>(param));
    return true;
  };
  obs_enum_sources(each, &found);
  obs_enum_scenes(each, &found);
  return MediaLogic::muffleJson(found);
}

} // namespace Muffle
