// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/PlannedPage.hpp"

#include "ui/Icons.hpp"
#include "ui/Widgets.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

namespace spindle::ui {

namespace {

struct PlannedInfo {
	QString title;
	QString stage;
	QString summary;
	QStringList scope;
	QStringList boundaries;
};

PlannedInfo infoFor(const QString &key)
{
	if (key == QLatin1String("music"))
		return {QStringLiteral("Music"), QStringLiteral("Stage 3"),
			QStringLiteral("Now-playing and music routing through Tonearm, which keeps its own independent releases."),
			{QStringLiteral("Now-playing metadata from Tonearm over an authenticated loopback channel"),
			 QStringLiteral("Dedicated music mixer track, excluded from the VOD track by default"),
			 QStringLiteral("Per-scene music ducking driven by the engine's real meters")},
			{QStringLiteral("No bundled or downloaded copyrighted music"),
			 QStringLiteral("Tonearm stays a separate app; Spindle Studio only talks to its local interface")}};
	if (key == QLatin1String("chat"))
		return {QStringLiteral("Chat"), QStringLiteral("Stage 3"),
			QStringLiteral("Twitch chat in the workspace and on stream, rendered by Liquid Glass Messages."),
			{QStringLiteral("Builds on the Stage 2 Twitch broker (device sign-in, tokens in Credential Manager)"),
			 QStringLiteral("Chat messages already reach Activity once you allow chat reading"),
			 QStringLiteral("Moderation actions with explicit confirmation")},
			{QStringLiteral("Chat text is never executed as HTML or script"),
			 QStringLiteral("No token in overlay URLs, logs, screenshots or SQLite")}};
	if (key == QLatin1String("alerts"))
		return {QStringLiteral("Alerts"), QStringLiteral("Stage 3"),
			QStringLiteral("EventSub-driven alerts with Enchantments visual packs, rendered natively."),
			{QStringLiteral("Follows, subscriptions, cheers and raids from EventSub"),
			 QStringLiteral("Bounded alert queue with replay and skip"),
			 QStringLiteral("Local asset packs with licence tags")},
			{QStringLiteral("No third-party proprietary assets without permission"),
			 QStringLiteral("Overlay transport is loopback-only and authenticated")}};
	if (key == QLatin1String("automation"))
		return {QStringLiteral("Automation"), QStringLiteral("Stage 4"),
			QStringLiteral("Automation Studio and Kerlo Bot: typed events in, reviewed actions out."),
			{QStringLiteral("Typed event bus shared by engine, Twitch broker and integrations"),
			 QStringLiteral("Channel-point rules mapped to scene and source actions"),
			 QStringLiteral("Dry-run and audit log for every rule")},
			{QStringLiteral("No arbitrary shell actions by default"),
			 QStringLiteral("Explicit consent for destructive or broadcast-affecting actions")}};
	if (key == QLatin1String("assets"))
		return {QStringLiteral("Assets"), QStringLiteral("Stage 2"),
			QStringLiteral("A local library for images, media and overlays used by scenes."),
			{QStringLiteral("Content hashes, licence notes and usage tracking per asset"),
			 QStringLiteral("Relink missing files across scene collections"),
			 QStringLiteral("Import from user-chosen folders only")},
			{QStringLiteral("Your private collection is never uploaded or published")}};
	return {QStringLiteral("Insights"), QStringLiteral("Stage 4"),
		QStringLiteral("Local history of stream health and channel activity."),
		{QStringLiteral("Recording and stream health timelines from real engine statistics"),
		 QStringLiteral("Channel metrics from the Twitch API after you authorise it"),
		 QStringLiteral("Stored locally in SQLite without secrets")},
		{QStringLiteral("No telemetry upload"), QStringLiteral("No values are shown until a real data source exists")}};
}

QWidget *bulletList(const QString &heading, const QStringList &items, QWidget *parent)
{
	auto *card = panel(parent, "Card");
	auto *lay = new QVBoxLayout(card);
	lay->setContentsMargins(18, 16, 18, 16);
	lay->setSpacing(8);
	lay->addWidget(label(heading, "PanelTitle"));
	for (const QString &item : items) {
		auto *row = new QHBoxLayout;
		row->setSpacing(10);
		auto *dot = new QLabel(card);
		dot->setPixmap(icon(QStringLiteral("check")).pixmap(QSize(14, 14)));
		row->addWidget(dot, 0, Qt::AlignTop);
		auto *text = label(item);
		text->setWordWrap(true);
		row->addWidget(text, 1);
		lay->addLayout(row);
	}
	return card;
}

} // namespace

PlannedPage::PlannedPage(const QString &key, QWidget *parent) : QScrollArea(parent)
{
	setWidgetResizable(true);
	setFrameShape(QFrame::NoFrame);
	const PlannedInfo info = infoFor(key);

	auto *content = new QWidget(this);
	auto *lay = new QVBoxLayout(content);
	lay->setContentsMargins(36, 30, 36, 30);
	lay->setSpacing(16);

	auto *titleRow = new QHBoxLayout;
	titleRow->setSpacing(12);
	titleRow->addWidget(label(info.title, "PageTitle"));
	titleRow->addWidget(chip(QStringLiteral("Planned · ") + info.stage, QStringLiteral("planned")));
	titleRow->addStretch(1);
	lay->addLayout(titleRow);

	auto *summary = label(info.summary);
	summary->setWordWrap(true);
	lay->addWidget(summary);
	auto *honest = label(QStringLiteral("This module is not part of the Stage 1 build. Nothing on this page is "
					    "simulated, and nothing here connects to an account or service."),
			     "Muted");
	honest->setWordWrap(true);
	lay->addWidget(honest);

	auto *cards = new QHBoxLayout;
	cards->setSpacing(14);
	cards->addWidget(bulletList(QStringLiteral("Planned scope"), info.scope, content), 1);
	cards->addWidget(bulletList(QStringLiteral("Boundaries"), info.boundaries, content), 1);
	lay->addLayout(cards);
	lay->addStretch(1);
	content->setMaximumWidth(980);

	auto *outer = new QWidget(this);
	auto *outerLay = new QHBoxLayout(outer);
	outerLay->setContentsMargins(0, 0, 0, 0);
	outerLay->addWidget(content, 1);
	outerLay->addStretch(0);
	setWidget(outer);
}

} // namespace spindle::ui
