// SPDX-License-Identifier: GPL-2.0-or-later
#include "ui/Theme.hpp"

#include <QApplication>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleFactory>

#include <windows.h>

namespace spindle::ui::theme {

namespace {
QString hex(const QColor &c)
{
	return c.name(QColor::HexRgb);
}

// Fusion always underlines access keys ("&Frame rate"). Windows shows them
// only when the "Underline access keys" accessibility setting is on, so
// follow that setting; the keys themselves work either way.
class StudioStyle final : public QProxyStyle {
public:
	explicit StudioStyle(QStyle *base) : QProxyStyle(base)
	{
		BOOL cues = FALSE;
		if (SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &cues, 0))
			m_cues = cues != FALSE;
	}

	int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
		      QStyleHintReturn *returnData) const override
	{
		if (hint == SH_UnderlineShortcut)
			return m_cues ? 1 : 0;
		return QProxyStyle::styleHint(hint, option, widget, returnData);
	}

private:
	bool m_cues = false;
};
} // namespace

QString fontFamily()
{
	// System fonts only. Segoe UI Variable ships with Windows 11; Segoe UI
	// is the Windows 10 fallback.
	const QStringList families = QFontDatabase::families();
	for (const char *candidate : {"Segoe UI Variable Text", "Segoe UI Variable", "Segoe UI"})
		if (families.contains(QLatin1String(candidate)))
			return QLatin1String(candidate);
	return QApplication::font().family();
}

QString styleSheet()
{
	QString s = QStringLiteral(R"(
* { outline: 0; }
QWidget { color: @text0; font-size: 10.5pt; }
QMainWindow, QDialog, QStackedWidget { background: @bg0; }
QToolTip { background: @bg3; color: @text0; border: 1px solid @line; padding: 6px 8px; border-radius: 6px; }

QFrame#Panel, QFrame#Card { background: @bg1; border: 1px solid @line; border-radius: 10px; }
QFrame#Panel QListWidget, QFrame#Panel QTreeWidget { background: transparent; }
QFrame#Sidebar { background: @bg1; border: none; border-right: 1px solid @line; }
QFrame#StatusStrip { background: @bg1; border: none; border-top: 1px solid @line; }
QFrame#PreviewFrame { background: @bg0; border: 1px solid @line; border-radius: 10px; }
QFrame#PreviewFrame[focused="true"] { border: 1px solid @lilac; }
QFrame#Divider { background: @line; max-height: 1px; min-height: 1px; border: none; }
QFrame#StudioHeader { background: @bg1; border: none; border-bottom: 1px solid @line; }
QFrame#StudioHeader QFrame#Divider { max-height: 28px; min-height: 28px; }
QLabel#HeaderTitle { font-size: 13pt; font-weight: 600; color: @text0; }
QFrame#Toolbar { background: @bg1; border: 1px solid @line; border-radius: 10px; }
QFrame#Toolbar QFrame#Divider { max-height: 20px; min-height: 20px; }
QFrame#Rail { background: @bg1; border: 1px solid @line; border-radius: 10px; }
QFrame#Strip { background: @bg1; border: 1px solid @line; border-radius: 10px; }
QFrame#Strip[selected="true"] { border: 1px solid @lilac; background: #1d1c27; }
QFrame#Elevated { background: @bg2; border: 1px solid @line; border-radius: 8px; }
QLabel#StripName { font-weight: 600; color: @text0; }
QLabel#Readout { color: @text0; font-size: 9.75pt; font-family: "Cascadia Mono", "Consolas", monospace; }
QLabel#ReadoutMuted { color: @text2; font-size: 9pt; font-family: "Cascadia Mono", "Consolas", monospace; }
QLabel#Track { color: @text0; font-size: 11.5pt; font-weight: 600; }
QLabel#Artwork { background: @bg2; border: 1px solid @line; border-radius: 8px; color: @text2; }

QLabel { background: transparent; }
QLabel#PageTitle { font-size: 17pt; font-weight: 600; color: @text0; }
QLabel#PanelTitle { font-size: 9.75pt; font-weight: 600; color: @text1; }
QLabel#SectionTitle { font-size: 12pt; font-weight: 600; color: @text0; }
QLabel#Hint, QLabel#Muted { color: @text2; font-size: 9.75pt; }
QLabel#Hint[tone="ok"], QLabel#Muted[tone="ok"] { color: @ok; }
QLabel#Hint[tone="warn"], QLabel#Muted[tone="warn"] { color: @warn; }
QLabel#Hint[tone="error"], QLabel#Muted[tone="error"] { color: @rec; }
QLabel#Value { color: @text0; }
QLabel#Metric { color: @text1; }
QLabel#TileValue { font-size: 15pt; font-weight: 600; color: @text0; }
QLabel#TileValue[tone="warn"] { color: @warn; }
QLabel#TileValue[tone="error"] { color: @rec; }
QLabel#TileValue[tone="muted"] { color: @text2; font-size: 12pt; font-weight: 500; }
QLabel#Brand { font-size: 11pt; font-weight: 600; color: @text0; }
QLabel#NavHeading { color: @text2; font-size: 8.25pt; font-weight: 600; letter-spacing: 0.4px; }
QLabel#NavHeading[collapsed="true"] { border-top: 1px solid @line; margin: 4px 12px 0 12px; }
QListView#ChatList { background: transparent; border: none; padding: 4px 0; }
QListView#ChatList::item { border: none; padding: 0; }
QListView#ChatList::item:selected { background: transparent; }
QFrame#ChatListFrame { background: @bg1; border: 1px solid @line; border-radius: 10px; }
QPushButton#ChatNewMessages { border-radius: 14px; padding: 5px 14px; }
QLabel[chip="true"] { border-radius: 9px; padding: 1px 8px; font-size: 9pt; border: 1px solid @line; color: @text1; background: @bg2; }
QLabel[chip="true"][tone="accent"] { color: @lilac; border-color: #4b4466; background: #1f1d2b; }
QLabel[tone="ok"] { color: @ok; }
QLabel[tone="warn"] { color: @warn; }
QLabel[tone="error"] { color: @rec; }
QLabel[tone="accent"] { color: @lilac; }
QLabel[chip="true"][tone="planned"] { color: @peach; border-color: #4d4136; background: #221d19; }
QLabel[chip="true"][tone="live"] { color: @ok; border-color: #31503f; background: #16201b; }
QLabel[chip="true"][tone="rec"] { color: @onRec; border-color: @rec; background: @rec; font-weight: 600; }
QLabel[chip="true"][tone="error"] { color: @rec; border-color: #5c3039; background: #241519; }
QLabel[chip="true"][tone="warn"] { color: @warn; border-color: #5a4728; background: #221c13; }

QPushButton { background: @bg2; color: @text0; border: 1px solid @line; border-radius: 8px; padding: 6px 14px; min-height: 22px; }
QPushButton[size="large"] { min-height: 26px; padding: 6px 18px; font-size: 11pt; border-radius: 9px; }
QPushButton:hover { background: @bg3; }
QPushButton:pressed { background: @bg4; }
QPushButton:focus { border: 1px solid @lilac; }
QPushButton:disabled { color: @text2; background: @bg1; border-color: @bg3; }
QPushButton[variant="primary"] { background: @lilac; color: #14121c; border: 1px solid @lilac; font-weight: 600; }
QPushButton[variant="primary"]:hover { background: #d6c6f3; }
QPushButton[variant="primary"]:focus { border: 2px solid @text0; }
QPushButton[variant="primary"]:disabled { background: @bg3; color: @text2; border-color: @bg3; }
QPushButton[variant="danger"] { color: @rec; border-color: #5c3039; }
QPushButton[variant="danger"]:hover { background: #241519; }
QPushButton[variant="danger"]:disabled { color: @text2; background: @bg1; border-color: @bg3; }
QPushButton[variant="record"] { color: @text0; border: 1px solid #6e3442; background: #221419; font-weight: 600; padding: 7px 16px; }
QPushButton[variant="record"]:hover { background: #2c1920; }
QPushButton[variant="record"]:disabled { color: @text2; background: @bg1; border-color: @bg3; }
QPushButton[variant="record"][state="active"] { background: @rec; color: @onRec; border-color: @rec; }
QPushButton[variant="onair"] { background: @rec; color: @onRec; border: 1px solid @rec; font-weight: 600; }
QPushButton[variant="onair"]:hover { background: #f38aa0; }
QPushButton[variant="onair"]:focus { border: 2px solid @text0; }
QPushButton[variant="onair"]:disabled { background: @bg3; color: @text2; border-color: @bg3; }
QPushButton[variant="record"][state="pending"] { background: #2c1920; color: @text1; border-color: #6e3442; }
QPushButton[variant="record"]:focus { border: 2px solid @lilac; }
QPushButton[variant="ghost"] { background: transparent; border: 1px solid transparent; color: @text1; }
QPushButton[variant="ghost"]:hover { background: @bg3; color: @text0; }
QPushButton[variant="ghost"]:focus { border: 1px solid @lilac; }
QPushButton[variant="ghost"]:disabled { background: transparent; color: @text2; }
QPushButton#TransportButton { min-height: 24px; padding: 7px 16px; font-size: 10.5pt; }
QPushButton[toggle="true"] { padding: 3px 8px; min-height: 20px; min-width: 22px; border-radius: 6px; color: @text2; font-size: 9.5pt; }
QPushButton[toggle="true"]:checked { background: #2a2540; color: @lilac; border-color: #4b4466; font-weight: 600; }
QPushButton[toggle="true"]:checked:hover { background: #312b4b; }
QPushButton[toggle="true"]:disabled { color: @text2; background: @bg1; border-color: @bg3; }
QPushButton[toggle="true"]:checked:disabled { color: @text2; background: #211e2e; border-color: @bg3; font-weight: 600; }
QProgressBar#AlertProgress { background: @bg0; border: none; border-radius: 3px; }
QProgressBar#AlertProgress::chunk { background: @lavender; border-radius: 3px; }

QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 4px; color: @text1; }
QToolButton:hover { background: @bg3; color: @text0; }
QToolButton:pressed { background: @bg4; }
QToolButton:checked { background: @bg4; color: @text0; }
QToolButton:focus { border: 1px solid @lilac; }
QToolButton:disabled { color: #545262; }
QToolButton::menu-indicator { image: none; width: 0px; }
QToolButton[menuButton="true"] { background: @bg2; color: @text0; border: 1px solid @line; border-radius: 8px; padding: 6px 28px 6px 14px; min-height: 22px; }
QToolButton[menuButton="true"]:hover { background: @bg3; }
QToolButton[menuButton="true"]:pressed, QToolButton[menuButton="true"]:open { background: @bg4; }
QToolButton[menuButton="true"]:focus { border: 1px solid @lilac; }
QToolButton[menuButton="true"]:disabled { color: @text2; background: @bg1; border-color: @bg3; }
QToolButton[menuButton="true"]::menu-indicator { image: url(:/res/images/chevron-down.svg); subcontrol-origin: padding; subcontrol-position: center right; right: 10px; width: 10px; height: 10px; }
QToolButton#NavButton { text-align: left; padding: 8px 10px; border-radius: 8px; color: @text1; border-left: 3px solid transparent; }
QToolButton#NavButton:hover { background: @bg3; color: @text0; }
QToolButton#NavButton:checked { background: @bg3; color: @text0; border-left: 3px solid @lilac; }
QToolButton#NavButton:focus { border: none; border-left: 3px solid transparent; }
QToolButton#NavButton:checked:focus { border: none; border-left: 3px solid @lilac; }
QToolButton#NavButton[kbdFocus="true"] { border: 1px solid @lilac; border-left: 3px solid @lilac; }

QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QPlainTextEdit, QTextEdit {
  background: @bg2; color: @text0; border: 1px solid @line; border-radius: 6px; padding: 4px 8px; selection-background-color: @bg4; min-height: 20px; }
QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus, QTextEdit:focus { border: 1px solid @lilac; }
QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled { color: @text2; background: @bg1; }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox QAbstractItemView { background: @bg2; border: 1px solid @line; selection-background-color: @bg4; color: @text0; padding: 4px; }
QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 16px; border: none; background: transparent; }

QCheckBox, QRadioButton { background: transparent; spacing: 8px; color: @text0; }
QCheckBox::indicator, QRadioButton::indicator { width: 16px; height: 16px; border: 1px solid #55536a; background: @bg2; }
QCheckBox::indicator { border-radius: 4px; }
QRadioButton::indicator { border-radius: 8px; }
QCheckBox::indicator:checked, QRadioButton::indicator:checked { background: @lilac; border-color: @lilac; }
QCheckBox:focus, QRadioButton:focus { color: @lilac; }
QCheckBox:disabled, QRadioButton:disabled { color: @text2; }

QListWidget, QTreeWidget, QTableWidget, QListView, QTreeView {
  background: @bg1; border: none; color: @text0; alternate-background-color: @bg2; }
QListWidget::item, QTreeWidget::item { padding: 6px 8px; border-radius: 6px; }
QListWidget::item:hover, QTreeWidget::item:hover { background: @bg3; }
QListWidget::item:selected, QTreeWidget::item:selected { background: @bg4; color: @text0; }
QListWidget:focus, QTreeWidget:focus, QTableWidget:focus, QListView:focus, QTreeView:focus, QTableView:focus { border: 1px solid @lilac; border-radius: 8px; }
QListWidget#SettingsNavList { background: transparent; }
QListWidget#SettingsNavList::item { padding: 8px 10px; margin: 1px 0; color: @text1; }
QListWidget#SettingsNavList::item:selected { background: @bg3; color: @text0; border-left: 3px solid @lilac; }
QFrame#SettingsNav { background: @bg1; border: none; border-right: 1px solid @line; }
QHeaderView::section { background: @bg1; color: @text2; border: none; border-bottom: 1px solid @line; padding: 6px 8px; }

QSlider::groove:horizontal { height: 4px; background: @bg4; border-radius: 2px; }
QSlider::sub-page:horizontal { background: @lavender; border-radius: 2px; }
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; background: @text0; border: 1px solid @line; }
QSlider::handle:horizontal:focus { background: @lilac; }
QSlider::groove:vertical { width: 4px; background: @bg4; border-radius: 2px; }
QSlider::add-page:vertical { background: @lavender; border-radius: 2px; }
QSlider::handle:vertical { width: 14px; height: 14px; margin: 0 -5px; border-radius: 7px; background: @text0; border: 1px solid @line; }
QSlider:focus { background: transparent; }
QSlider::handle:focus { background: @lilac; }

QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: @bg4; border-radius: 3px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #4a4c5c; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: @bg4; border-radius: 3px; min-width: 28px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QScrollArea { border: none; background: transparent; }
QScrollArea > QWidget > QWidget { background: transparent; }

QTabWidget::pane { border: none; background: transparent; }
QTabWidget::tab-bar { left: 4px; }
QTabBar { background: transparent; }
QTabBar::tab { background: transparent; color: @text1; padding: 6px 12px; margin: 0 2px 6px 0; border-radius: 7px; border: 1px solid transparent; }
QTabBar::tab:hover { background: @bg2; color: @text0; }
QTabBar::tab:selected { background: @bg3; color: @text0; border-color: @line; }
QTabBar::tab:focus { border-color: @lilac; }

QMenu { background: @bg2; border: 1px solid @line; padding: 6px; border-radius: 8px; }
QMenu::item { padding: 6px 18px 6px 10px; border-radius: 5px; }
QMenu::item:selected { background: @bg4; }
QMenu::item:disabled { color: @text2; }
QMenu::separator { height: 1px; background: @line; margin: 4px 6px; }

QSplitter::handle { background: transparent; }
QSplitter::handle:horizontal { width: 6px; }
QSplitter::handle:vertical { height: 6px; }
QSplitter::handle:hover { background: @bg3; }

QGroupBox { border: 1px solid @line; border-radius: 10px; margin-top: 18px; padding: 12px; background: @bg1; }
QGroupBox::title { subcontrol-origin: margin; left: 12px; padding: 0 4px; color: @text1; font-weight: 600; }
QProgressBar { background: @bg2; border: 1px solid @line; border-radius: 4px; text-align: center; color: @text1; }
QProgressBar::chunk { background: @lavender; border-radius: 3px; }
QMessageBox { background: @bg1; }
QDialogButtonBox QPushButton { min-width: 72px; }
)");
	const struct {
		const char *token;
		QColor color;
	} tokens[] = {{"@bg0", bg0},   {"@bg1", bg1},     {"@bg2", bg2},           {"@bg3", bg3},           {"@bg4", bg4},
		      {"@line", line}, {"@text0", text0}, {"@text1", text1},       {"@text2", text2},       {"@lilac", lilac},
		      {"@lavender", lavender}, {"@peach", peach}, {"@gold", gold}, {"@mauve", mauve},       {"@rec", rec},
		      {"@ok", ok},     {"@warn", warn},         {"@onRec", onRec}};
	for (const auto &t : tokens)
		s.replace(QLatin1String(t.token), hex(t.color));
	return s;
}

void apply(QApplication &app)
{
	app.setStyle(new StudioStyle(QStyleFactory::create(QStringLiteral("Fusion"))));

	QPalette p;
	p.setColor(QPalette::Window, bg0);
	p.setColor(QPalette::WindowText, text0);
	p.setColor(QPalette::Base, bg2);
	p.setColor(QPalette::AlternateBase, bg1);
	p.setColor(QPalette::ToolTipBase, bg3);
	p.setColor(QPalette::ToolTipText, text0);
	p.setColor(QPalette::Text, text0);
	p.setColor(QPalette::Button, bg2);
	p.setColor(QPalette::ButtonText, text0);
	p.setColor(QPalette::BrightText, Qt::white);
	p.setColor(QPalette::Highlight, bg4);
	p.setColor(QPalette::HighlightedText, text0);
	p.setColor(QPalette::Link, lilac);
	p.setColor(QPalette::PlaceholderText, text2);
	p.setColor(QPalette::Disabled, QPalette::Text, text2);
	p.setColor(QPalette::Disabled, QPalette::ButtonText, text2);
	p.setColor(QPalette::Disabled, QPalette::WindowText, text2);
	app.setPalette(p);

	QFont f(fontFamily());
	f.setPointSizeF(10.5);
	f.setHintingPreference(QFont::PreferNoHinting);
	app.setFont(f);
	app.setStyleSheet(styleSheet());
}

} // namespace spindle::ui::theme
