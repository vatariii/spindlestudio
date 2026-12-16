// SPDX-License-Identifier: GPL-2.0-or-later
//
// A list of asynchronous QA steps run one after another: each step gets a
// "next" callback to call when it is done (after timers, waits or signals).
#pragma once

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
	void then(std::function<void(std::function<void()>)> s) { list.append(std::move(s)); }
	void run()
	{
		if (index >= list.size()) {
			if (done)
				done();
			return;
		}
		auto s = list.at(index++);
		auto self = shared_from_this();
		s([self]() { QTimer::singleShot(0, [self]() { self->run(); }); });
	}
};

inline QString compactJson(const QJsonObject &o)
{
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

} // namespace spindle::qa
