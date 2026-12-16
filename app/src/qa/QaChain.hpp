// SPDX-License-Identifier: GPL-2.0-or-later
//
// A list of asynchronous QA steps run one after another: each step gets a
// "next" callback to call when it is done (after timers, waits or signals).
#pragma once

#include "qa/QaGeneration.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

namespace spindle::qa {

struct Chain : std::enable_shared_from_this<Chain> {
	QVector<std::function<void(std::function<void()>)>> list;
	std::function<void()> done;
	int index = 0;
	// The step this chain belongs to; it stops once that step timed out.
	const quint64 generation = currentGeneration();
	void then(std::function<void(std::function<void()>)> s) { list.append(std::move(s)); }
	void run()
	{
		if (generationAbandoned(generation))
			return;
		auto self = shared_from_this();
		runAsGeneration(generation, [self]() {
			if (self->index >= self->list.size()) {
				if (self->done)
					self->done();
				return;
			}
			auto s = self->list.at(self->index++);
			s([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
		});
	}
};

inline QString compactJson(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

} // namespace spindle::qa
