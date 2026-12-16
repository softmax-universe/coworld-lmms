/*
 * AideAudio.cpp - what LMMS lets the cogent hear
 *
 * Copyright (c) 2026 Softmax, Inc.
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include <QDataStream>
#include <QElapsedTimer>
#include <QFileInfo>
#include <fftw3.h>
#include <array>
#include <numbers>
#include "SampleDecoder.h"
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "AudioEngine.h"
#include "AudioFileOgg.h"
#include "AudioFileWave.h"
#include "Engine.h"
#include "Mixer.h"
#include "OutputSettings.h"
#include "SampleFrame.h"
#include "Song.h"
#include "lmms_constants.h"
#include "lmmsconfig.h"

namespace lmms
{

namespace
{

// One answer is one frame of at most 1 MiB, and base64 makes four bytes of
// three: this much audio fits with room for the rest of the answer.
constexpr qint64 MaxEncodedBytes = 700'000;
constexpr double MaxSeconds = 60;
// The cogent decides how long it waits for a pull. LMMS takes no action
// while a render runs, so it gives one up after this long.
constexpr qint64 MaxRenderMs = 20'000;
constexpr double Silence = 1e-4; // -80 dB of full scale.

double rounded(double value) { return QString::number(value, 'g', 4).toDouble(); }

// Analyze both sides separately so an out-of-phase sound stays visible.
// Plan on the GUI thread. Only the render thread executes this plan.
class ListeningStats
{
public:
	explicit ListeningStats(int rate) : m_rate(rate)
	{
		for (int i = 0; i < Size; ++i)
		{
			m_window[i] = std::sin(std::numbers::pi * (i + 0.5) / Size);
		}
	}
	~ListeningStats() { if (m_plan) { fftwf_destroy_plan(m_plan); } }
	ListeningStats(const ListeningStats&) = delete;
	ListeningStats& operator=(const ListeningStats&) = delete;

	void add(const SampleFrame& frame)
	{
		const double l = frame.left(), r = frame.right();
		m_left += l * l;
		m_right += r * r;
		m_cross += l * r;
		if (std::abs(l) >= 1 || std::abs(r) >= 1) { ++m_fullScale; }
		m_power += (l * l + r * r) / 2;
		if (++m_count == m_rate / 10) { envelope(); }
		m_block[m_used++] = frame;
		if (m_used == Size) { spectrum(); }
	}

	QJsonObject finish()
	{
		if (m_used) { spectrum(); }
		if (m_count) { envelope(); }
		QJsonArray bands;
		for (double energy : m_bands) { bands.append(m_total ? rounded(energy / m_total) : 0); }
		return {{"spectrum_available", bool(m_plan)}, {"band_fractions", bands}, {"power_centroid_hz", m_total ? rounded(m_weighted / m_total) : 0},
			{"stereo_correlation", m_left && m_right ? QJsonValue(rounded(m_cross / std::sqrt(m_left * m_right))) : QJsonValue::Null},
			{"full_scale_frames", m_fullScale}, {"rms_100ms", m_envelope}};
	}

private:
	void envelope()
	{
		m_envelope.append(rounded(std::sqrt(m_power / m_count)));
		m_count = 0;
		m_power = 0;
	}

	void spectrum()
	{
		if (!m_plan) { m_used = 0; return; }
		for (int side = 0; side < 2; ++side)
		{
			for (int i = 0; i < m_used; ++i) { m_in[i] = m_block[i][side] * m_window[i]; }
			std::fill(m_in + m_used, m_in + Size, 0);
			fftwf_execute(m_plan);
			for (int i = 1; i <= Size / 2; ++i)
			{
				const double hz = double(i) * m_rate / Size;
				const double re = m_out[i][0], im = m_out[i][1];
				const double power = re * re + im * im;
				m_bands[hz < 80 ? 0 : hz < 250 ? 1 : hz < 2000 ? 2 : hz < 6000 ? 3 : 4] += power;
				m_weighted += power * hz;
				m_total += power;
			}
		}
		// Half-overlap keeps transients at block boundaries audible to the analyzer.
		if (m_used == Size) { std::copy_n(m_block + Size / 2, Size / 2, m_block); }
		m_used = Size / 2;
	}

	static constexpr int Size = 2048;
	int m_rate, m_count = 0, m_used = Size / 2, m_fullScale = 0;
	double m_left = 0, m_right = 0, m_cross = 0, m_power = 0, m_weighted = 0, m_total = 0;
	QJsonArray m_envelope;
	std::array<double, 5> m_bands{};
	SampleFrame m_block[Size]{};
	float m_window[Size], m_in[Size];
	fftwf_complex m_out[Size / 2 + 1];
	fftwf_plan m_plan = fftwf_plan_dft_r2c_1d(Size, m_in, m_out, FFTW_ESTIMATE);
};

// Only files in the factory catalogue are eligible for remote audition.
AideResult preview(const QString& name, bool analysisOnly)
{
	const auto library = aide::describeLibrary();
	const QString root = library.value("samples_dir").toString();
	const QString path = QFileInfo(root + "/" + name).canonicalFilePath();
	if (root.isEmpty() || !library.value("samples").toArray().contains(name) || !path.startsWith(root + "/"))
	{
		return aideInvalid("Choose a sample from library.samples.");
	}
	const auto decoded = SampleDecoder::decode(path);
	if (!decoded || decoded->data.empty() || decoded->sampleRate <= 0) { return aideFailed("Cannot decode sample."); }
	const quint32 rate = decoded->sampleRate;
	const quint32 frames = std::min<size_t>(decoded->data.size(), (MaxEncodedBytes - 44) / 4);
	ListeningStats stats(rate);
	QByteArray wav;
	QDataStream stream(&wav, QIODevice::WriteOnly);
	stream.setByteOrder(QDataStream::LittleEndian);
	stream.writeRawData("RIFF", 4);
	stream << quint32(36 + frames * 4);
	stream.writeRawData("WAVEfmt ", 8);
	stream << quint32(16) << quint16(1) << quint16(2) << rate << quint32(rate * 4) << quint16(4) << quint16(16);
	stream.writeRawData("data", 4);
	stream << quint32(frames * 4);
	for (quint32 i = 0; i < frames; ++i)
	{
		const auto& frame = decoded->data[i];
		stats.add(frame);
		if (!analysisOnly)
		{
			for (int side = 0; side < 2; ++side) { stream << qint16(std::clamp(frame[side], -1.f, 1.f) * 32767); }
		}
	}
	QJsonObject result{{"sample", name}, {"sample_rate", int(rate)}, {"channels", 2},
		{"seconds", rounded(double(frames) / rate)}, {"truncated", frames < decoded->data.size()}, {"analysis", stats.finish()}};
	if (!analysisOnly)
	{
		result.insert("format", "wav");
		result.insert("mime", "audio/wav");
		result.insert("bytes", int(wav.size()));
		result.insert("base64", QString::fromLatin1(wav.toBase64()));
	}
	return AideResult(result);
}

/*! Plays some bars of the song into a file, where nobody hears them, and
 *  keeps only what one mixer channel carried. It is the project export's
 *  own loop, with the mixer's tap in place of the master output. */
class AideRender : public QThread
{
public:
	AideRender(AudioFileDevice* file, int channel, f_cnt_t maxFrames, QObject* parent) :
		QThread(parent),
		m_file(file),
		m_tap(Engine::audioEngine()->framesPerPeriod()),
		m_maxFrames(maxFrames)
	{
		Engine::mixer()->setChannelTap(channel, m_tap.data());
	}

	~AideRender() override
	{
		m_abort = true;
		wait();
		Engine::mixer()->setChannelTap(-1, nullptr);
	}

	void run() override
	{
		Song* song = Engine::getSong();
		AudioEngine* engine = Engine::audioEngine();
		QElapsedTimer clock;
		clock.start();
		song->startExport();
		// What the engine's own start and stop do, which only the export may call.
		m_file->startProcessing();
		while (!song->isExportDone() && !m_abort)
		{
			if (clock.elapsed() > MaxRenderMs) { m_slow = true; break; }
			if (m_frames >= m_maxFrames) { m_long = true; break; }
			engine->renderNextPeriod();
			for (const SampleFrame& frame : m_tap)
			{
				m_stats.add(frame);
				m_peak[0] = std::max(m_peak[0], std::abs(frame.left()));
				m_peak[1] = std::max(m_peak[1], std::abs(frame.right()));
				m_squares[0] += static_cast<double>(frame.left()) * frame.left();
				m_squares[1] += static_cast<double>(frame.right()) * frame.right();
			}
			m_file->writeBuffer(m_tap.data(), m_tap.size());
			m_frames += m_tap.size();
		}
		m_file->stopProcessing();
		song->stopExport();
	}

	QJsonObject analysis() { return m_stats.finish(); }
	bool tookTooLong() const { return m_slow; }
	bool ranTooLong() const { return m_long; }
	f_cnt_t frames() const { return m_frames; }
	float peak(int side) const { return m_peak[side]; }
	double rms(int side) const { return m_frames > 0 ? std::sqrt(m_squares[side] / m_frames) : 0; }

private:
	ListeningStats m_stats{static_cast<int>(Engine::audioEngine()->baseSampleRate())};
	AudioFileDevice* m_file;
	std::vector<SampleFrame> m_tap;
	f_cnt_t m_maxFrames, m_frames = 0;
	float m_peak[2] = {0, 0};
	double m_squares[2] = {0, 0};
	std::atomic<bool> m_abort = false;
	bool m_slow = false, m_long = false;
};

bool rendering = false;

// The formats this copy of LMMS was built to encode.
QJsonObject formatArgument()
{
#ifdef LMMS_HAVE_OGGVORBIS
	return {{"type", "string"}, {"enum", QJsonArray{"ogg", "wav"}}, {"default", "ogg"},
		{"description", "`ogg` is Ogg Vorbis. `wav` is 16-bit PCM, only a few seconds of which fit."}};
#else
	return {{"type", "string"}, {"enum", QJsonArray{"wav"}}, {"default", "wav"},
		{"description", "16-bit PCM, only a few seconds of which fit."}};
#endif
}

void readAudio(AideSurface& surface, const QJsonObject& args, AideReply answer)
{
	Song* song = Engine::getSong();
	AudioEngine* engine = Engine::audioEngine();
	// The arguments are not what a pull of `audio` takes; LMMS cannot render now; or the render did not work.
	const auto refuse = [&answer](const QString& why) { answer(aideInvalid(why)); };
	const auto notNow = [&answer](const QString& why) { answer(aideBusy(why)); };
	const auto fail = [&answer](const QString& why) { answer(aideFailed(why)); };

	static const QStringList known{"mixer_channel", "bars", "format", "bitrate", "analysis_only", "sample"};
	for (const QString& key : args.keys())
	{
		if (!known.contains(key)) { return refuse(QString("A pull of `audio` takes `%1`, not `%2`.").arg(known.join("`, `"), key)); }
	}
	const bool analysisOnly = args.value("analysis_only").toBool();
	if (args.contains("analysis_only") && !args.value("analysis_only").isBool()) { return refuse("analysis_only must be boolean."); }
	if (args.contains("sample"))
	{
		if (args.contains("bars") || args.contains("mixer_channel") || args.contains("format") || args.contains("bitrate"))
		{
			return refuse("Sample previews take only sample and analysis_only.");
		}
		return answer(preview(args.value("sample").toString(), analysisOnly));
	}
	const int channel = args.value("mixer_channel").toInt(args.contains("mixer_channel") ? -1 : 0);
	if (channel < 0 || channel >= Engine::mixer()->numChannels())
	{
		return refuse(QString("`mixer_channel` must be the index of a mixer channel, from 0 (the master) to %1.")
			.arg(Engine::mixer()->numChannels() - 1));
	}
	AideRange range;
	QString error;
	if (args.contains("bars"))
	{
		if (!aide::rangeOfBars(args.value("bars"), range, error)) { return refuse(error); }
	}
	else
	{
		song->updateLength();
		range = {false, 0, song->length() * song->ticksPerBar()};
		if (range.end == 0) { return refuse("The song is empty: there is nothing to hear."); }
	}
#ifdef LMMS_HAVE_OGGVORBIS
	const QString format = args.value("format").toString("ogg");
	if (format != "ogg" && format != "wav") { return refuse("`format` is `ogg` or `wav`."); }
#else
	const QString format = args.value("format").toString("wav");
	if (format != "wav") { return refuse("This copy of LMMS was built without Ogg Vorbis: `format` is `wav`."); }
#endif
	const int bitrate = args.value("bitrate").toInt(args.contains("bitrate") ? -1 : 64);
	if (bitrate < 32 || bitrate > 192) { return refuse("`bitrate` is from 32 to 192, in kbit/s."); }

	const double seconds = TimePos::ticksToMilliseconds(range.end - range.begin, song->getTempo()) / 1000;
	if (seconds > MaxSeconds)
	{
		return refuse(QString("Those bars are %1 seconds at this tempo, and one pull returns at most %2. Ask for fewer bars.")
			.arg(qRound(seconds)).arg(MaxSeconds));
	}
	if (song->isPlaying() || song->isPaused())
	{
		return notNow("LMMS is playing, and a render would stop what the user hears. Stop playback with the "
			"`transport` actuator, or pull again when it has stopped.");
	}
	if (rendering || song->isExporting()) { return notNow("LMMS is rendering already. Pull again when that is done."); }
	if (song->isLoadingProject()) { return notNow("LMMS is loading a project. Pull again when the `project` sensor reports it."); }

	// The export's own encoders write to a file; it lives as long as this render.
	auto folder = std::make_shared<QTemporaryDir>();
	if (!folder->isValid()) { return fail("LMMS could not make a temporary folder to render in: " + folder->errorString()); }
	const QString path = folder->filePath("pull." + format);
	const sample_rate_t sampleRate = engine->baseSampleRate();
	const OutputSettings settings(sampleRate, bitrate, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::Stereo);
	const tick_t wasAt = song->getPlayPos(Song::PlayMode::Song).getTicks();

	rendering = true;
	engine->storeAudioDevice();
	bool opened = false;
	AudioFileDevice* file = nullptr;
#ifdef LMMS_HAVE_OGGVORBIS
	if (format == "ogg") { file = AudioFileOgg::getInst(path, settings, DEFAULT_CHANNELS, engine, opened); }
#endif
	if (!file) { file = AudioFileWave::getInst(path, settings, DEFAULT_CHANNELS, engine, opened); }
	if (!opened)
	{
		delete file;
		engine->restoreAudioDevice();
		rendering = false;
		return fail("LMMS could not start the audio encoder.");
	}
	// As the project export does: the change of device is the GUI thread's to make.
	engine->setAudioDevice(file, false);
	song->setExportRange(TimePos(range.begin), TimePos(range.end));
	auto* render = new AideRender(file, channel, static_cast<f_cnt_t>((MaxSeconds + 1) * sampleRate), &surface);
	QObject::connect(render, &QThread::finished, &surface,
		[render, folder, path, format, channel, range, wasAt, sampleRate, analysisOnly, answer] {
			Song* song = Engine::getSong();
			Engine::mixer()->setChannelTap(-1, nullptr);
			// Deletes the file device, which finishes the file.
			Engine::audioEngine()->restoreAudioDevice();
			song->setPlayPos(wasAt, Song::PlayMode::Song);
			const bool slow = render->tookTooLong(), tooLong = render->ranTooLong();
			const double seconds = static_cast<double>(render->frames()) / sampleRate;
			const QJsonObject peak{{"left", rounded(render->peak(0))}, {"right", rounded(render->peak(1))}};
			const QJsonObject rms{{"left", rounded(render->rms(0))}, {"right", rounded(render->rms(1))}};
			const bool silent = render->peak(0) < Silence && render->peak(1) < Silence;
			const auto analysis = render->analysis();
			render->deleteLater();
			rendering = false;
			if (slow)
			{
				return answer(aideFailed(QString("The render took more than %1 seconds, which is as long as "
					"LMMS lets one take. Ask for fewer bars.").arg(MaxRenderMs / 1000)));
			}
			if (tooLong)
			{
				return answer(aideInvalid(QString("Those bars play for more than %1 seconds, the most one "
					"pull returns. Ask for fewer bars.").arg(MaxSeconds)));
			}
			QFile rendered(path);
			if (!rendered.open(QFile::ReadOnly)) { return answer(aideFailed("LMMS could not read back what it rendered.")); }
			const QByteArray encoded = analysisOnly ? QByteArray{} : rendered.readAll();
			if (encoded.size() > MaxEncodedBytes)
			{
				return answer(AideResult::refused("too_large", QString("The audio is %1 bytes, and one pull returns at most %2. "
					"Ask for fewer bars%3.").arg(encoded.size()).arg(MaxEncodedBytes)
					.arg(format == "wav" ? ", or for `ogg`" : ", or a lower `bitrate`")));
			}
			const int ticksPerBar = song->ticksPerBar();
			QJsonObject result{
				{"mixer_channel", channel}, {"name", Engine::mixer()->mixerChannel(channel)->m_name},
				{"bars", QJsonArray{range.begin / ticksPerBar + 1, (range.end - 1) / ticksPerBar + 1}},
				{"start", range.begin}, {"end", range.end},
				{"seconds", rounded(seconds)}, {"sample_rate", static_cast<int>(sampleRate)}, {"channels", 2},
				{"analysis", analysis}, {"peak", peak}, {"rms", rms}, {"silent", silent}};
			if (!analysisOnly)
			{
				result.insert("format", format);
				result.insert("mime", format == "ogg" ? "audio/ogg" : "audio/wav");
				result.insert("bytes", int(encoded.size()));
				result.insert("base64", QString::fromLatin1(encoded.toBase64()));
			}
			answer(AideResult(result));
		});
	render->start();
}

} // namespace

void registerAideAudio(AideSurface& surface)
{
	const auto optional = [](QJsonObject schema) {
		schema.insert("optional", true);
		return schema;
	};
	surface.addSensor("audio",
		"What some bars sound like: LMMS renders them where nobody hears them and answers with the audio, as "
		"base64 in `base64`, and with the `peak` and `rms` level of each side as fractions of full scale. "
		"`silent` is true when nothing sounded. It is one mixer channel as it leaves that channel, after its "
		"effects and fader, or the master, which is the whole mix. Muted tracks are left out, as in an export. "
		"The audio is at most 60 seconds and 700,000 bytes: ask for a few bars. LMMS must not be playing, and "
		"takes no action until the render has answered.",
		{},
		{
			{"sample", optional({{"type", "string"}, {"description", "Preview a library sample as WAV instead of rendering. Only analysis_only may accompany it. Check truncated."}})},
			{"analysis_only", optional({{"type", "boolean"}, {"description", "Omit audio bytes. Analysis includes rms_100ms, full_scale_frames, stereo_correlation, power_centroid_hz and band_fractions split at 80/250/2000/6000 Hz."}})},
			{"mixer_channel", optional({{"type", "integer"}, {"minimum", 0}, {"default", 0},
				{"description", "The index of the mixer channel to hear. 0 is the master."}})},
			{"bars", optional({{"type", "array"}, {"items", QJsonObject{{"type", "integer"}, {"minimum", 1}}},
				{"minItems", 2}, {"maxItems", 2},
				{"description", "`[first, last]`, counted from 1. Without it: the whole song."}})},
			{"format", optional(formatArgument())},
			{"bitrate", optional({{"type", "integer"}, {"minimum", 32}, {"maximum", 192}, {"default", 64},
				{"description", "For `ogg`: the quality, as roughly this many kbit/s. Lower is smaller."}})},
		},
		[&surface](const QJsonObject& args, AideReply reply) { readAudio(surface, args, std::move(reply)); });
}

} // namespace lmms
