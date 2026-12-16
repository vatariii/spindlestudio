// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QJsonObject>
#include <QString>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace spindle::qa {

// QA diagnostics only (SPINDLE_QA_GFX_SAMPLER): samples the call stack of
// libobs's graphics thread about every 5 ms, so a report can say where its
// time goes (for example inside render_display: presenting, waiting on a
// lock, drawing). While the thread is suspended the sampler only reads its
// registers and walks the x64 unwind data into a buffer allocated up front,
// so it never waits on a lock the suspended thread might hold; names are
// looked up after sampling stops. Suspending the thread costs it a few
// microseconds per sample, and the sampler's high-resolution timer keeps the
// process's timer fine even while its window is hidden (which by itself
// changes frame pacing: ObsEngine::updateFramePacing), so runs with the
// sampler are not comparison runs.
class GraphicsSampler {
public:
	GraphicsSampler() = default;
	~GraphicsSampler();
	GraphicsSampler(const GraphicsSampler &) = delete;
	GraphicsSampler &operator=(const GraphicsSampler &) = delete;

	bool start(QString *why);
	void stop();
	// Names the sampled stacks and writes the full table to textPath.
	QJsonObject report(const QString &textPath);

private:
	static constexpr int kDepth = 40;
	static constexpr size_t kMaxSamples = 200000;
	struct Sample {
		uint64_t pc[kDepth];
		uint32_t depth;
		uint32_t pad;
	};

	void run();

	std::thread m_thread;
	std::atomic<bool> m_stop{false};
	unsigned long m_tid = 0;
	void *m_handle = nullptr;
	std::vector<Sample> m_samples; // reserved in start(); written only by the sampler
	std::atomic<size_t> m_count{0};
	std::atomic<uint64_t> m_failures{0};
};

} // namespace spindle::qa
