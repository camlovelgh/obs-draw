#include "draw-dock.hpp"
#include "draw-source.h"
#include "magnifier-utils.hpp"
#include "name-dialog.hpp"
#include "obs-websocket-api.h"
#include "version.h"
#include <graphics/matrix4.h>
#include <obs-module.h>
#include <QColorDialog>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <util/platform.h>
#include <algorithm>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#endif

OBS_DECLARE_MODULE()
OBS_MODULE_AUTHOR("Exeldro");
OBS_MODULE_USE_DEFAULT_LOCALE("draw-dock", "en-US")

static DrawDock *draw_dock = nullptr;

namespace {
class MagnifierFlowLayout final : public QLayout {
public:
	explicit MagnifierFlowLayout(QWidget *parent = nullptr, int margin = 4, int hSpacing = 5, int vSpacing = 4)
		: QLayout(parent), m_hSpace(hSpacing), m_vSpace(vSpacing)
	{
		setContentsMargins(margin, 3, margin, 3);
	}

	~MagnifierFlowLayout() override
	{
		while (QLayoutItem *item = takeAt(0))
			delete item;
	}

	void addItem(QLayoutItem *item) override { m_items.append(item); }
	Qt::Orientations expandingDirections() const override { return {}; }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
	int count() const override { return m_items.size(); }
	QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
	QLayoutItem *takeAt(int index) override
	{
		if (index >= 0 && index < m_items.size())
			return m_items.takeAt(index);
		return nullptr;
	}
	QSize minimumSize() const override
	{
		QSize size;
		for (const QLayoutItem *item : m_items)
			size = size.expandedTo(item->minimumSize());
		const QMargins m = contentsMargins();
		size += QSize(m.left() + m.right(), m.top() + m.bottom());
		return size;
	}
	QSize sizeHint() const override
	{
		int totalW = 0;
		int maxH = 0;
		for (int i = 0; i < m_items.size(); ++i) {
			const QSize sh = m_items[i]->sizeHint();
			totalW += sh.width() + (i > 0 ? m_hSpace : 0);
			maxH = (std::max)(maxH, sh.height());
		}
		const QMargins m = contentsMargins();
		return QSize(totalW + m.left() + m.right(), maxH + m.top() + m.bottom());
	}
	void setGeometry(const QRect &rect) override
	{
		QLayout::setGeometry(rect);
		doLayout(rect, false);
	}

private:
	int doLayout(const QRect &rect, bool testOnly) const
	{
		const QMargins m = contentsMargins();
		const QRect eff = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
		struct RowEntry {
			QLayoutItem *item;
			QSize size;
			int x;
		};
		QList<RowEntry> row;
		int x = eff.x();
		int y = eff.y();
		int lineHeight = 0;

		auto flushRow = [&]() {
			if (!testOnly) {
				for (const RowEntry &e : row) {
					const int yOff = (lineHeight - e.size.height()) / 2;
					e.item->setGeometry(QRect(QPoint(e.x, y + yOff), e.size));
				}
			}
			row.clear();
		};

		for (QLayoutItem *item : m_items) {
			const QSize sz = item->sizeHint();
			int nextX = x + sz.width();
			if (!row.isEmpty() && nextX > eff.right() + 1) {
				flushRow();
				x = eff.x();
				y += lineHeight + m_vSpace;
				lineHeight = 0;
				nextX = x + sz.width();
			}
			row.append({item, sz, x});
			x = nextX + m_hSpace;
			lineHeight = (std::max)(lineHeight, sz.height());
		}
		flushRow();
		return y + lineHeight - rect.y() + m.bottom();
	}

	QList<QLayoutItem *> m_items;
	int m_hSpace = 5;
	int m_vSpace = 4;
};
} // namespace

MODULE_EXTERN struct obs_source_info draw_source_info;

MODULE_EXTERN void load_gs_image_functions();

bool obs_module_load()
{
	blog(LOG_INFO, "[Draw Dock] loaded version %s", PROJECT_VERSION);
	obs_register_source(&draw_source_info);
	const auto main_window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	obs_frontend_push_ui_translation(obs_module_get_string);
	draw_dock = new DrawDock(main_window);
	obs_frontend_add_dock_by_id("DrawDock", obs_module_text("DrawDock"), draw_dock);
	obs_frontend_pop_ui_translation();
	load_gs_image_functions();

	return true;
}

void obs_module_post_load(void)
{
	if (draw_dock) {
		draw_dock->PostLoad();
	}
}

void obs_module_unload() {}

MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("Description");
}

MODULE_EXPORT const char *obs_module_name(void)
{
	return obs_module_text("DrawDock");
}

#ifdef _WIN32
#if QT_VERSION < QT_VERSION_CHECK(6, 4, 0)
#define GENERIC_MONITOR_NAME QStringLiteral("Generic PnP Monitor")

struct MonitorData {
	const wchar_t *id;
	MONITORINFOEX info;
	bool found;
};

static BOOL CALLBACK GetMonitorCallback(HMONITOR monitor, HDC, LPRECT, LPARAM param)
{
	MonitorData *data = (MonitorData *)param;

	if (GetMonitorInfoW(monitor, &data->info)) {
		if (wcscmp(data->info.szDevice, data->id) == 0) {
			data->found = true;
			return false;
		}
	}

	return true;
}

QString GetMonitorName(const QString &id)
{
	MonitorData data = {};
	data.id = (const wchar_t *)id.utf16();
	data.info.cbSize = sizeof(data.info);

	EnumDisplayMonitors(nullptr, nullptr, GetMonitorCallback, (LPARAM)&data);
	if (!data.found) {
		return GENERIC_MONITOR_NAME;
	}

	UINT32 numPath, numMode;
	if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPath, &numMode) != ERROR_SUCCESS) {
		return GENERIC_MONITOR_NAME;
	}

	std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPath);
	std::vector<DISPLAYCONFIG_MODE_INFO> modes(numMode);

	if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPath, paths.data(), &numMode, modes.data(), nullptr) != ERROR_SUCCESS) {
		return GENERIC_MONITOR_NAME;
	}

	DISPLAYCONFIG_TARGET_DEVICE_NAME target;
	bool found = false;

	paths.resize(numPath);
	for (size_t i = 0; i < numPath; ++i) {
		const DISPLAYCONFIG_PATH_INFO &path = paths[i];

		DISPLAYCONFIG_SOURCE_DEVICE_NAME s;
		s.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
		s.header.size = sizeof(s);
		s.header.adapterId = path.sourceInfo.adapterId;
		s.header.id = path.sourceInfo.id;

		if (DisplayConfigGetDeviceInfo(&s.header) == ERROR_SUCCESS &&
		    wcscmp(data.info.szDevice, s.viewGdiDeviceName) == 0) {
			target.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
			target.header.size = sizeof(target);
			target.header.adapterId = path.sourceInfo.adapterId;
			target.header.id = path.targetInfo.id;
			found = DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS;
			break;
		}
	}

	if (!found) {
		return GENERIC_MONITOR_NAME;
	}

	return QString::fromWCharArray(target.monitorFriendlyDeviceName);
}
#endif
#endif

static inline QColor color_from_int(long long val)
{
	return QColor(val & 0xff, (val >> 8) & 0xff, (val >> 16) & 0xff, (val >> 24) & 0xff);
}

static inline long long color_to_int(QColor color)
{
	auto shift = [&](unsigned val, int shift) {
		return ((val & 0xff) << shift);
	};

	return shift(color.red(), 0) | shift(color.green(), 8) | shift(color.blue(), 16) | shift(color.alpha(), 24);
}

#ifdef _WIN32
bool IsAlwaysOnTop(QWidget *window)
{
	DWORD exStyle = GetWindowLong((HWND)window->winId(), GWL_EXSTYLE);
	return (exStyle & WS_EX_TOPMOST) != 0;
}
#else
bool IsAlwaysOnTop(QWidget *window)
{
	return (window->windowFlags() & Qt::WindowStaysOnTopHint) != 0;
}
#endif

#ifdef _WIN32
void SetAlwaysOnTop(QWidget *window, bool enable)
{
	HWND hwnd = (HWND)window->winId();
	SetWindowPos(hwnd, enable ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}
#else
void SetAlwaysOnTop(QWidget *window, bool enable)
{
	Qt::WindowFlags flags = window->windowFlags();

	if (enable) {
		flags |= Qt::WindowStaysOnTopHint;
	} else {
		flags &= ~Qt::WindowStaysOnTopHint;
	}

	window->setWindowFlags(flags);
	window->show();
}
#endif

DrawDock::DrawDock(QWidget *_parent) : QFrame(_parent), eventFilter(BuildEventFilter()), preview(new OBSQTDisplay(this))
{
	auto ml = new QVBoxLayout(this);
	ml->setContentsMargins(0, 0, 0, 0);
	ml->setSpacing(2);
	setLayout(ml);

	obs_enter_graphics();

	gs_render_start(true);
	gs_vertex2f(0.0f, 0.0f);
	gs_vertex2f(0.0f, 1.0f);
	gs_vertex2f(1.0f, 0.0f);
	gs_vertex2f(1.0f, 1.0f);
	box = gs_render_save();
	char *magnifierEffectPath = obs_module_file("effects/magnifier.effect");
	magnifierEffect = gs_effect_create_from_file(magnifierEffectPath, nullptr);
	bfree(magnifierEffectPath);
	if (magnifierEffect) {
		magnifierImageParam = gs_effect_get_param_by_name(magnifierEffect, "image");
		magnifierMaskParam = gs_effect_get_param_by_name(magnifierEffect, "mask_image");
		magnifierCenterParam = gs_effect_get_param_by_name(magnifierEffect, "center");
		magnifierRegionMinParam = gs_effect_get_param_by_name(magnifierEffect, "region_min");
		magnifierRegionMaxParam = gs_effect_get_param_by_name(magnifierEffect, "region_max");
		magnifierCanvasSizeParam = gs_effect_get_param_by_name(magnifierEffect, "canvas_size");
		magnifierFactorParam = gs_effect_get_param_by_name(magnifierEffect, "magnification");
		magnifierShapeParam = gs_effect_get_param_by_name(magnifierEffect, "shape_type");
		magnifierSpotlightParam = gs_effect_get_param_by_name(magnifierEffect, "spotlight_enabled");
		magnifierCameraZoomParam = gs_effect_get_param_by_name(magnifierEffect, "camera_zoom");
	}

	obs_leave_graphics();
	obs_add_tick_callback(MagnifierTick, this);
	obs_add_main_rendered_callback(DrawMagnifierOutput, this);

	const auto path = obs_module_config_path("config.json");
	config = obs_data_create_from_json_file_safe(path, "bak");
	bfree(path);
	if (!config) {
		config = obs_data_create();
	}

	signal_handler_t *sh = obs_get_signal_handler();
	signal_handler_connect(sh, "source_create", source_create, this);
	signal_handler_connect(sh, "source_transition_start", source_transition_start, this);
	signal_handler_connect(sh, "video_reset", video_reset, this);

	toolbar = new QToolBar();
	toolbar->setIconSize(QSize(18, 18));
	toolbar->setStyleSheet(QStringLiteral("QToolBar { spacing: 4px; padding: 2px 4px; }"));
	ml->addWidget(toolbar);

	auto a = toolbar->addAction(QString::fromUtf8(obs_module_text("Config")), [this] {
		if (!draw_source) {
			return;
		}
		QMenu menu;

		auto toolMenu = menu.addMenu(QString::fromUtf8(obs_module_text("FavoriteTools")));

		obs_data_array_t *tools = obs_data_get_array(config, "tools");
		auto count = obs_data_array_count(tools);
		for (size_t i = 0; i < count; i++) {
			obs_data_t *ts = obs_data_array_item(tools, i);
			if (!ts) {
				continue;
			}
			auto tm = toolMenu->addMenu(CreateToolIcon(ts), QString::fromUtf8(obs_data_get_string(ts, "tool_name")));
			tm->addAction(QString::fromUtf8(obs_module_text("SetToCurrent")), [this, i, ts] {
				if (!draw_source) {
					return;
				}
				obs_data_t *gdss = obs_source_get_settings(draw_source);
				obs_data_t *settings = obs_data_get_obj(ts, "settings");
				obs_data_set_int(settings, "tool", obs_data_get_int(gdss, "tool"));
				obs_data_set_string(settings, "tool_image_file", obs_data_get_string(gdss, "tool_image_file"));
				obs_data_set_int(settings, "tool_color", obs_data_get_int(gdss, "tool_color"));
				obs_data_set_double(settings, "tool_size", obs_data_get_double(gdss, "tool_size"));
				obs_data_set_double(settings, "tool_alpha", obs_data_get_double(gdss, "tool_alpha"));
				obs_data_release(settings);
				obs_data_release(gdss);
				auto action = toolbar->actions().at(i + 1);
				action->setIcon(CreateToolIcon(ts));
			});
			tm->addAction(QString::fromUtf8(obs_module_text("Remove")), [this, tools, i, ts] {
				auto action = toolbar->actions().at(i + 1);
				for (auto j = favoriteToolHotkeys.begin(); j != favoriteToolHotkeys.end(); j++) {
					if (j->second.first == action || j->second.second == ts) {
						obs_hotkey_unregister(j->first);
						favoriteToolHotkeys.erase(j);
						break;
					}
				}
				toolbar->removeAction(action);
				obs_data_array_erase(tools, i);
				SaveConfig();
			});
			obs_data_release(ts);
		}
		obs_data_array_release(tools);
		if (count) {
			toolMenu->addSeparator();
		}
		toolMenu->addAction(QString::fromUtf8(obs_module_text("AddCurrent")), [this] {
			QAction *tca = nullptr;
			foreach(QAction * action, toolbar->actions())
			{
				if (toolCombo == toolbar->widgetForAction(action)) {
					tca = action;
				}
			}
			if (!tca) {
				return;
			}
			std::string name;
			if (!NameDialog::AskForName(this, QString::fromUtf8(obs_module_text("ToolName")), name)) {
				return;
			}
			if (name.empty()) {
				return;
			}

			obs_data_array_t *tools = obs_data_get_array(config, "tools");
			if (!tools) {
				tools = obs_data_array_create();
				obs_data_set_array(config, "tools", tools);
			}
			obs_data_t *gdss = obs_source_get_settings(draw_source);
			obs_data_t *tool = obs_data_create();
			obs_data_set_string(tool, "tool_name", name.c_str());
			obs_data_t *settings = obs_data_create();
			obs_data_set_int(settings, "tool", obs_data_get_int(gdss, "tool"));
			obs_data_set_string(settings, "tool_image_file", obs_data_get_string(gdss, "tool_image_file"));
			obs_data_set_int(settings, "tool_color", obs_data_get_int(gdss, "tool_color"));
			obs_data_set_double(settings, "tool_size", obs_data_get_double(gdss, "tool_size"));
			obs_data_set_double(settings, "tool_alpha", obs_data_get_double(gdss, "tool_alpha"));
			obs_data_release(gdss);
			obs_data_set_obj(tool, "settings", settings);
			obs_data_release(settings);
			obs_data_array_push_back(tools, tool);
			obs_data_array_release(tools);
			toolbar->insertAction(tca, AddFavoriteTool(tool));
			obs_data_release(tool);
			SaveConfig();
		});

		obs_data_t *settings = obs_source_get_settings(draw_source);
		auto cursorMenu = menu.addMenu(QString::fromUtf8(obs_module_text("Cursor")));

		auto a = cursorMenu->addAction(QString::fromUtf8(obs_module_text("Show")));
		a->setCheckable(true);

		a->setChecked(obs_data_get_bool(settings, "show_cursor"));

		connect(a, &QAction::triggered, [this, a] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_data_create();
			obs_data_set_bool(settings, "show_cursor", a->isChecked());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});
		a = cursorMenu->addAction(QString::fromUtf8(obs_module_text("CursorHide")));
		a->setCheckable(true);
		a->setChecked(obs_data_get_bool(settings, "cursor_hide"));
		connect(a, &QAction::triggered, [this, a] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_data_create();
			obs_data_set_bool(settings, "cursor_hide", a->isChecked());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});
		auto wa = new QWidgetAction(cursorMenu);
		auto cursorHide = new QDoubleSpinBox();
		cursorHide->setSuffix("s");
		cursorHide->setValue(obs_data_get_double(settings, "cursor_hide_time"));
		cursorHide->setRange(0.0, 100.0);
		cursorHide->setEnabled(a->isChecked());
		wa->setDefaultWidget(cursorHide);
		cursorMenu->addAction(wa);

		connect(cursorHide, &QDoubleSpinBox::valueChanged, [this, cursorHide] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_data_create();
			obs_data_set_double(settings, "cursor_hide_time", cursorHide->value());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});

		cursorMenu->addAction(QString::fromUtf8(obs_module_text("Color")), [this] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_source_get_settings(draw_source);
			QColor color = color_from_int(obs_data_get_int(settings, "cursor_color"));
			obs_data_release(settings);
			color = QColorDialog::getColor(color, this, QString::fromUtf8(obs_module_text("CursorColor")));
			if (!color.isValid()) {
				return;
			}
			if (!draw_source) {
				return;
			}
			settings = obs_data_create();
			obs_data_set_int(settings, "cursor_color", color_to_int(color));
			obs_data_set_string(settings, "cursor_file", "");
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});
		cursorMenu->addAction(QString::fromUtf8(obs_module_text("CursorImage")), [this] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_source_get_settings(draw_source);
			const char *path = obs_data_get_string(settings, "cursor_file");
			obs_data_release(settings);
			QString fileName = QFileDialog::getOpenFileName(this, QString::fromUtf8(obs_module_text("CursorImage")),
									QString::fromUtf8(path), image_filter);
			if (fileName.isEmpty()) {
				return;
			}
			if (!draw_source) {
				return;
			}
			settings = obs_data_create();
			obs_data_set_string(settings, "cursor_file", fileName.toUtf8().constData());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});
		a = cursorMenu->addAction(QString::fromUtf8(obs_module_text("CursorCustomSize")));
		a->setCheckable(true);
		a->setChecked(obs_data_get_bool(settings, "cursor_custom_size"));
		connect(a, &QAction::triggered, [this, a] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_data_create();
			obs_data_set_bool(settings, "cursor_custom_size", a->isChecked());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});
		wa = new QWidgetAction(cursorMenu);
		auto cursorSize = new QDoubleSpinBox();
		cursorSize->setSuffix("px");
		cursorSize->setValue(obs_data_get_double(settings, "cursor_size"));
		cursorSize->setRange(0.0, 1000.0);
		cursorSize->setEnabled(a->isChecked());
		wa->setDefaultWidget(cursorSize);
		cursorMenu->addAction(wa);

		connect(cursorSize, &QDoubleSpinBox::valueChanged, [this, cursorSize] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_data_create();
			obs_data_set_double(settings, "cursor_size", cursorSize->value());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});

		a = menu.addAction(QString::fromUtf8(obs_module_text("ClearOnSceneTransition")));
		a->setCheckable(true);
		a->setChecked(obs_data_get_bool(settings, "clear_on_scene_transition"));
		connect(a, &QAction::triggered, [this, a] {
			if (!draw_source) {
				return;
			}
			obs_data_t *settings = obs_data_create();
			obs_data_set_bool(settings, "clear_on_scene_transition", a->isChecked());
			obs_source_update(draw_source, settings);
			obs_data_release(settings);
		});

		menu.addSeparator();

		menu.addAction(QString::fromUtf8(obs_module_text("Undo")), [this] {
			if (draw_source) {
				proc_handler_t *ph = obs_source_get_proc_handler(draw_source);
				if (!ph) {
					return;
				}
				calldata_t d = {};
				proc_handler_call(ph, "undo", &d);
			}
			obs_source_t *scene_source = obs_frontend_get_current_scene();
			if (!scene_source) {
				return;
			}
			obs_scene_t *scene = obs_scene_from_source(scene_source);
			if (!scene) {
				scene = obs_group_from_source(scene_source);
			}
			obs_source_release(scene_source);
			if (!scene) {
				return;
			}
			obs_scene_enum_items(scene, scene_undo, nullptr);
		});

		menu.addAction(QString::fromUtf8(obs_module_text("Redo")), [this] {
			if (draw_source) {
				proc_handler_t *ph = obs_source_get_proc_handler(draw_source);
				if (!ph) {
					return;
				}
				calldata_t d = {};
				proc_handler_call(ph, "redo", &d);
			}
			obs_source_t *scene_source = obs_frontend_get_current_scene();
			if (!scene_source) {
				return;
			}
			obs_scene_t *scene = obs_scene_from_source(scene_source);
			if (!scene) {
				scene = obs_group_from_source(scene_source);
			}
			obs_source_release(scene_source);
			if (!scene) {
				return;
			}
			obs_scene_enum_items(scene, scene_redo, nullptr);
		});
		auto undoMenu = menu.addMenu(QString::fromUtf8(obs_module_text("UndoMax")));
		auto undowa = new QWidgetAction(undoMenu);
		auto maxUndo = new QSpinBox();
		maxUndo->setValue(obs_data_get_int(settings, "max_undo"));
		maxUndo->setRange(0, 1000);
		undowa->setDefaultWidget(maxUndo);
		undoMenu->addAction(undowa);

		connect(maxUndo, &QSpinBox::valueChanged, [this, maxUndo] {
			if (draw_source) {
				obs_data_t *settings = obs_data_create();
				obs_data_set_int(settings, "max_undo", maxUndo->value());
				obs_source_update(draw_source, settings);
				obs_data_release(settings);
			}
		});

		obs_data_release(settings);

		menu.addSeparator();
		auto d = (QDockWidget *)parent();
		auto action = menu.addAction(QString::fromUtf8(obs_module_text("Fullscreen")));
		auto fullMenu = new QMenu();
		action->setMenu(fullMenu);
		QList<QScreen *> screens = QGuiApplication::screens();
		for (int i = 0; i < screens.size(); i++) {
			QScreen *screen = screens[i];
			QRect screenGeometry = screen->geometry();
			qreal ratio = screen->devicePixelRatio();
			QString name = "";
#if defined(_WIN32) && QT_VERSION < QT_VERSION_CHECK(6, 4, 0)
			QTextStream fullname(&name);
			fullname << GetMonitorName(screen->name());
			fullname << " (";
			fullname << (i + 1);
			fullname << ")";
#elif defined(__APPLE__) || defined(_WIN32)
			name = screen->name();
#else
			name = screen->model().simplified();

			if (name.length() > 1 && name.endsWith("-"))
				name.chop(1);
#endif
			name = name.simplified();

			if (name.length() == 0) {
				name = QString("%1 %2")
					       .arg(QString::fromUtf8(obs_frontend_get_locale_string("Display")))
					       .arg(QString::number(i + 1));
			}
			QString str = QString("%1: %2x%3 @ %4,%5")
					      .arg(name, QString::number(screenGeometry.width() * ratio),
						   QString::number(screenGeometry.height() * ratio),
						   QString::number(screenGeometry.x()), QString::number(screenGeometry.y()));

			QAction *a = fullMenu->addAction(str, this, SLOT(OpenFullScreenProjector()));
			a->setProperty("monitor", i);
		}
		action->setCheckable(true);
		action->setChecked(d->parent() == nullptr && config && obs_data_get_bool(config, "fullscreen"));

		action = menu.addAction(QString::fromUtf8(obs_module_text("Dock")), [this] {
			auto dock = (QDockWidget *)parent();
			auto main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
			if (!dock->parent()) {
				dock->setParent(main);
				dock->showNormal();
				if (!prevGeometry.isNull()) {
					if (dock->isFloating() != prevFloating)
						dock->setFloating(prevFloating);
					dock->setGeometry(prevGeometry);
					if (!prevFloating)
						main->addDockWidget(prevArea, dock);
				} else {
					if (dock->isFloating())
						dock->setFloating(false);
					dock->resize(860, 530);
					if (main->dockWidgetArea(dock) == Qt::NoDockWidgetArea)
						main->addDockWidget(Qt::LeftDockWidgetArea, dock);
				}
			} else {
				dock->showNormal();
				if (dock->isFloating())
					dock->setFloating(false);
				dock->resize(860, 530);
				if (main->dockWidgetArea(dock) == Qt::NoDockWidgetArea)
					main->addDockWidget(Qt::LeftDockWidgetArea, dock);
			}
			if (config) {
				obs_data_set_bool(config, "fullscreen", false);
				obs_data_set_bool(config, "windowed", false);
			}
		});
		action->setCheckable(true);
		action->setChecked(d->parent() != nullptr);
		action = menu.addAction(QString::fromUtf8(obs_module_text("Windowed")), [this] {
			auto dock = (QDockWidget *)parent();
			if (dock->parent()) {
				prevGeometry = dock->geometry();
				prevFloating = dock->isFloating();
				auto main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
				prevArea = main->dockWidgetArea(dock);
			}
			if (!dock->isFloating())
				dock->setFloating(true);
			if (dock->parent())
				dock->setParent(nullptr);
			dock->showNormal();
			dock->resize(860, 530);
			if (config) {
				obs_data_set_bool(config, "fullscreen", false);
				obs_data_set_bool(config, "windowed", true);
			}
		});
		action->setCheckable(true);
		action->setChecked(d->parent() == nullptr && (!config || obs_data_get_bool(config, "windowed")));
		action = menu.addAction(QString::fromUtf8(obs_module_text("AlwaysOnTop")), [&] {
			auto dock = (QDockWidget *)parent();
			bool aot = !IsAlwaysOnTop(dock);
			SetAlwaysOnTop(dock, aot);
			if (config)
				obs_data_set_bool(config, "always_on_top", aot);
		});
		action->setCheckable(true);
		action->setChecked(IsAlwaysOnTop((QDockWidget *)parent()));

		menu.addSeparator();
		menu.addAction(QString::fromUtf8("Draw (" PROJECT_VERSION ")"),
			       [] { QDesktopServices::openUrl(QUrl("https://obsproject.com/forum/resources/draw.2081/")); });
		menu.addAction(QString::fromUtf8("By Exeldro"), [] { QDesktopServices::openUrl(QUrl("https://www.exeldro.com")); });

		menu.exec(QCursor::pos());
	});
	toolbar->widgetForAction(a)->setProperty("themeID", "propertiesIconSmall");
	toolbar->widgetForAction(a)->setProperty("class", "icon-gear");

	clearHotkey = obs_hotkey_register_frontend("draw_clear", obs_module_text("DrawClear"), clear_hotkey, this);
	auto hotkeys = obs_data_get_array(config, "clear_hotkey");
	if (hotkeys) {
		obs_hotkey_load(clearHotkey, hotkeys);
		obs_data_array_release(hotkeys);
	}
	showHideHotkey = obs_hotkey_pair_register_frontend("draw_show", obs_module_text("DrawShow"), "draw_hide",
							   obs_module_text("DrawHide"), show_hotkey, hide_hotkey, this, this);

	obs_data_array_t *show_hotkeys = obs_data_get_array(config, "show_hotkey");
	obs_data_array_t *hide_hotkeys = obs_data_get_array(config, "hide_hotkey");
	obs_hotkey_pair_load(showHideHotkey, show_hotkeys, hide_hotkeys);
	obs_data_array_release(show_hotkeys);
	obs_data_array_release(hide_hotkeys);

	magnifierToggleHotkey = obs_hotkey_register_frontend(
		"draw_magnifier_toggle", obs_module_text("DrawMagnifierToggle"), magnifier_toggle_hotkey, this);
	if (obs_data_array_t *magToggleHotkeys = obs_data_get_array(config, "magnifier_toggle_hotkey")) {
		obs_hotkey_load(magnifierToggleHotkey, magToggleHotkeys);
		obs_data_array_release(magToggleHotkeys);
	}
	magnifierShapeHotkey = obs_hotkey_register_frontend(
		"draw_magnifier_shape_next", obs_module_text("DrawMagnifierNextShape"), magnifier_shape_hotkey, this);
	if (obs_data_array_t *magShapeHotkeys = obs_data_get_array(config, "magnifier_shape_hotkey")) {
		obs_hotkey_load(magnifierShapeHotkey, magShapeHotkeys);
		obs_data_array_release(magShapeHotkeys);
	}
	magnifierExecuteHotkey = obs_hotkey_register_frontend(
		"draw_magnifier_execute", obs_module_text("DrawMagnifierExecute"), magnifier_execute_hotkey, this);
	if (obs_data_array_t *magExecHotkeys = obs_data_get_array(config, "magnifier_execute_hotkey")) {
		obs_hotkey_load(magnifierExecuteHotkey, magExecHotkeys);
		obs_data_array_release(magExecHotkeys);
	}
	magnifierCameraZoomHotkey = obs_hotkey_register_frontend(
		"draw_magnifier_camera_zoom", obs_module_text("DrawMagnifierCameraZoom"), magnifier_camera_zoom_hotkey,
		this);
	if (obs_data_array_t *magCamHotkeys = obs_data_get_array(config, "magnifier_camera_zoom_hotkey")) {
		obs_hotkey_load(magnifierCameraZoomHotkey, magCamHotkeys);
		obs_data_array_release(magCamHotkeys);
	}

	obs_data_array_t *tools = obs_data_get_array(config, "tools");
	auto count = obs_data_array_count(tools);
	for (size_t i = 0; i < count; i++) {
		obs_data_t *ts = obs_data_array_item(tools, i);
		if (!ts) {
			continue;
		}
		toolbar->addAction(AddFavoriteTool(ts));
		obs_data_release(ts);
	}
	obs_data_array_release(tools);

	toolCombo = new QComboBox;
	toolCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	toolCombo->setMinimumContentsLength(6);
	auto demoColor = palette().buttonText().color();
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_NONE), obs_module_text("None"), QVariant(TOOL_NONE));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_PENCIL), obs_module_text("Pencil"), QVariant(TOOL_PENCIL));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_BRUSH), obs_module_text("Brush"), QVariant(TOOL_BRUSH));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_LINE), obs_module_text("Line"), QVariant(TOOL_LINE));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_RECTANGLE_OUTLINE), obs_module_text("RectangleOutline"),
			   QVariant(TOOL_RECTANGLE_OUTLINE));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_RECTANGLE_FILL), obs_module_text("RectangleFill"),
			   QVariant(TOOL_RECTANGLE_FILL));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_ELLIPSE_OUTLINE), obs_module_text("EllipseOutline"),
			   QVariant(TOOL_ELLIPSE_OUTLINE));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_ELLIPSE_FILL), obs_module_text("EllipseFill"),
			   QVariant(TOOL_ELLIPSE_FILL));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_SELECT_RECTANGLE), obs_module_text("SelectRectangle"),
			   QVariant(TOOL_SELECT_RECTANGLE));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_SELECT_ELLIPSE), obs_module_text("SelectEllipse"),
			   QVariant(TOOL_SELECT_ELLIPSE));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_STAMP), obs_module_text("Stamp"), QVariant(TOOL_STAMP));
	toolCombo->addItem(CreateToolIcon(demoColor, TOOL_IMAGE), obs_module_text("Image"), QVariant(TOOL_IMAGE));

	magnifierToolbar = new QWidget(this);
	magnifierToolbar->setObjectName(QStringLiteral("magnifierToolbar"));
	magnifierToolbar->setStyleSheet(QStringLiteral(
		"#magnifierToolbar { border-top: 1px solid palette(mid); }"
		"#magnifierToolbar QToolButton { padding: 3px 8px; border-radius: 4px; border: 1px solid palette(mid); }"
		"#magnifierToolbar QToolButton:checked { background-color: palette(highlight); color: palette(highlighted-text); border-color: palette(highlight); }"
		"#magnifierToolbar QToolButton:disabled { opacity: 0.45; }"));
	auto *magLayout = new MagnifierFlowLayout(magnifierToolbar, 4, 5, 4);
	magnifierToolbar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);

	magnifierAction = new QAction(CreateMagnifierIcon(false), QString::fromUtf8(obs_module_text("Magnifier")), this);
	magnifierAction->setCheckable(true);
	magnifierAction->setToolTip(QString::fromUtf8(obs_module_text("MagnifierTooltip")));
	connect(magnifierAction, &QAction::toggled, [this](bool enabled) {
		magnifierSelecting = enabled;
		magnifierDragging = false;
		magnifierDragMode = MAGNIFIER_DRAG_NONE;
		magnifierDraftRegion = QRect();
		magnifierFreehandDraftPoints.clear();
		hasMagnifierRegion = false;
		magnifierExecuting = false;
		magnifierRegion = QRect();
		magnifierFreehandNormPoints.clear();
		magnifierAction->setIcon(CreateMagnifierIcon(enabled));
		if (magnifierExecuteAction) {
			magnifierExecuteAction->blockSignals(true);
			magnifierExecuteAction->setChecked(false);
			magnifierExecuteAction->setEnabled(enabled);
			magnifierExecuteAction->setText(QString::fromUtf8(obs_module_text("MagnifierExecute")));
			magnifierExecuteAction->setIcon(CreateMagnifierExecuteIcon(false));
			magnifierExecuteAction->blockSignals(false);
		}
		if (enabled) {
			magnifierZoom.store(1.0f);
			magnifierTargetZoom.store(1.0f);
			const int curShape = magnifierShapeCombo
						     ? ClampMagnifierShape(magnifierShapeCombo->currentData().toInt())
						     : MAGNIFIER_SHAPE_RECTANGLE;
			if (curShape == MAGNIFIER_SHAPE_FULLSCREEN)
				preview->unsetCursor();
			else
				preview->setCursor(Qt::CrossCursor);
			UpdateMagnifierBadgeTexture();
			if (draw_source) {
				obs_mouse_event leaveEvent = {};
				obs_source_send_mouse_move(draw_source, &leaveEvent, true);
			}
		} else {
			preview->unsetCursor();
			magnifierZoomSpeed.store((float)zoomSpeedSpin->value());
			magnifierTargetZoom.store(1.0f);
		}
		UpdateMagnifierToolbarVisibility();
		preview->update();
	});
	magnifierButton = new QToolButton(magnifierToolbar);
	magnifierButton->setDefaultAction(magnifierAction);
	magnifierButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	magnifierButton->setIconSize(QSize(16, 16));
	magLayout->addWidget(magnifierButton);

	auto *sep1 = new QFrame(magnifierToolbar);
	sep1->setFrameShape(QFrame::VLine);
	sep1->setFrameShadow(QFrame::Sunken);
	magLayout->addWidget(sep1);

	magnifierShapeCombo = new QComboBox(magnifierToolbar);
	magnifierShapeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
	magnifierShapeCombo->setIconSize(QSize(16, 16));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_FULLSCREEN),
				     QString::fromUtf8(obs_module_text("MagnifierFullscreen")),
				     int(MAGNIFIER_SHAPE_FULLSCREEN));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_RECTANGLE),
				     QString::fromUtf8(obs_module_text("MagnifierRectangle")),
				     int(MAGNIFIER_SHAPE_RECTANGLE));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_ROUNDED_RECT),
				     QString::fromUtf8(obs_module_text("MagnifierRoundedRect")),
				     int(MAGNIFIER_SHAPE_ROUNDED_RECT));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_CIRCLE),
				     QString::fromUtf8(obs_module_text("MagnifierCircle")),
				     int(MAGNIFIER_SHAPE_CIRCLE));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_ELLIPSE),
				     QString::fromUtf8(obs_module_text("MagnifierEllipse")),
				     int(MAGNIFIER_SHAPE_ELLIPSE));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_CAPSULE),
				     QString::fromUtf8(obs_module_text("MagnifierCapsule")),
				     int(MAGNIFIER_SHAPE_CAPSULE));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_DIAMOND),
				     QString::fromUtf8(obs_module_text("MagnifierDiamond")),
				     int(MAGNIFIER_SHAPE_DIAMOND));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_HEXAGON),
				     QString::fromUtf8(obs_module_text("MagnifierHexagon")),
				     int(MAGNIFIER_SHAPE_HEXAGON));
	magnifierShapeCombo->addItem(CreateMagnifierShapeIcon(MAGNIFIER_SHAPE_FREEHAND),
				     QString::fromUtf8(obs_module_text("MagnifierFreehand")),
				     int(MAGNIFIER_SHAPE_FREEHAND));
	magnifierShapeCombo->setToolTip(QString::fromUtf8(obs_module_text("MagnifierShapeTooltip")));
	int initialShape = MAGNIFIER_SHAPE_FULLSCREEN;
	if (config && obs_data_has_user_value(config, "magnifier_shape")) {
		initialShape = ClampMagnifierShape((int)obs_data_get_int(config, "magnifier_shape"));
	} else if (config && obs_data_has_user_value(config, "magnifier_ellipse")) {
		initialShape = obs_data_get_bool(config, "magnifier_ellipse") ? MAGNIFIER_SHAPE_ELLIPSE
									      : MAGNIFIER_SHAPE_RECTANGLE;
	}
	const int initialShapeIdx = magnifierShapeCombo->findData(initialShape);
	magnifierShapeCombo->setCurrentIndex(initialShapeIdx >= 0 ? initialShapeIdx : 0);
	magnifierShapeType.store(initialShape == MAGNIFIER_SHAPE_FULLSCREEN ? MAGNIFIER_SHAPE_RECTANGLE : initialShape);
	magLayout->addWidget(magnifierShapeCombo);
	connect(magnifierShapeCombo, &QComboBox::currentIndexChanged, [this](int) {
		const int shape = ClampMagnifierShape(magnifierShapeCombo->currentData().toInt());
		magnifierShapeType.store(shape == MAGNIFIER_SHAPE_FULLSCREEN ? MAGNIFIER_SHAPE_RECTANGLE : shape);
		if (config)
			obs_data_set_int(config, "magnifier_shape", shape);
		if (shape == MAGNIFIER_SHAPE_FULLSCREEN) {
			magnifierDragging = false;
			magnifierDragMode = MAGNIFIER_DRAG_NONE;
			hasMagnifierRegion = false;
			magnifierRegion = QRect();
			magnifierDraftRegion = QRect();
			magnifierFreehandDraftPoints.clear();
			magnifierFreehandNormPoints.clear();
			if (preview)
				preview->unsetCursor();
		} else if (shape == MAGNIFIER_SHAPE_FREEHAND && magnifierFreehandNormPoints.size() < 3 &&
			   hasMagnifierRegion) {
			magnifierFreehandNormPoints = {QPointF(0.0, 0.0), QPointF(1.0, 0.0), QPointF(1.0, 1.0),
						       QPointF(0.0, 1.0)};
			RebuildFreehandMaskTexture();
		}
		UpdateMagnifierBadgeTexture();
		UpdateMagnifierOutput();
		preview->update();
	});
	magnificationSpin = new QDoubleSpinBox(magnifierToolbar);
	magnificationSpin->setRange(1.0, 8.0);
	magnificationSpin->setSingleStep(0.25);
	const double initialMagnification =
		(config && obs_data_has_user_value(config, "magnifier_factor"))
			? std::clamp(obs_data_get_double(config, "magnifier_factor"), 1.0, 8.0)
			: 2.0;
	magnificationSpin->setValue(initialMagnification);
	magnificationSpin->setSuffix(QString::fromUtf8(obs_module_text("MagnificationSuffix")));
	magnificationSpin->setToolTip(QString::fromUtf8(obs_module_text("MagnificationTooltip")));
	magLayout->addWidget(magnificationSpin);
	connect(magnificationSpin, &QDoubleSpinBox::valueChanged, [this](double value) {
		if (config)
			obs_data_set_double(config, "magnifier_factor", value);
		UpdateMagnifierBadgeTexture();
		UpdateMagnifierOutput();
		preview->update();
	});
	zoomSpeedSpin = new QDoubleSpinBox(magnifierToolbar);
	zoomSpeedSpin->setRange(0.25, 12.0);
	zoomSpeedSpin->setSingleStep(0.25);
	const double initialZoomSpeed =
		(config && obs_data_has_user_value(config, "magnifier_zoom_speed"))
			? std::clamp(obs_data_get_double(config, "magnifier_zoom_speed"), 0.25, 12.0)
			: 2.0;
	zoomSpeedSpin->setValue(initialZoomSpeed);
	magnifierZoomSpeed.store((float)initialZoomSpeed);
	zoomSpeedSpin->setSuffix(QString::fromUtf8(obs_module_text("ZoomSpeedSuffix")));
	zoomSpeedSpin->setToolTip(QString::fromUtf8(obs_module_text("ZoomSpeedTooltip")));
	magLayout->addWidget(zoomSpeedSpin);
	connect(zoomSpeedSpin, &QDoubleSpinBox::valueChanged, [this](double value) {
		magnifierZoomSpeed.store((float)value);
		if (config)
			obs_data_set_double(config, "magnifier_zoom_speed", value);
	});

	auto *sep2 = new QFrame(magnifierToolbar);
	sep2->setFrameShape(QFrame::VLine);
	sep2->setFrameShadow(QFrame::Sunken);
	magLayout->addWidget(sep2);

	magnifierExecuteAction = new QAction(
		CreateMagnifierExecuteIcon(false), QString::fromUtf8(obs_module_text("MagnifierExecute")), this);
	magnifierExecuteAction->setCheckable(true);
	magnifierExecuteAction->setEnabled(false);
	magnifierExecuteAction->setToolTip(QString::fromUtf8(obs_module_text("MagnifierExecuteTooltip")));
	connect(magnifierExecuteAction, &QAction::toggled, [this](bool execute) {
		const bool canExecute = magnifierAction && magnifierAction->isChecked();
		if (execute && !canExecute) {
			magnifierExecuteAction->blockSignals(true);
			magnifierExecuteAction->setChecked(false);
			magnifierExecuteAction->blockSignals(false);
			return;
		}
		magnifierExecuting = execute && canExecute;
		magnifierExecuteAction->setText(QString::fromUtf8(
			obs_module_text(magnifierExecuting ? "MagnifierStop" : "MagnifierExecute")));
		magnifierExecuteAction->setIcon(CreateMagnifierExecuteIcon(magnifierExecuting));
		if (magnifierExecuting) {
			UpdateMagnifierOutput();
		} else {
			magnifierZoomSpeed.store((float)zoomSpeedSpin->value());
			magnifierTargetZoom.store(1.0f);
		}
		preview->update();
	});
	magnifierExecuteButton = new QToolButton(magnifierToolbar);
	magnifierExecuteButton->setDefaultAction(magnifierExecuteAction);
	magnifierExecuteButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	magnifierExecuteButton->setIconSize(QSize(16, 16));
	magLayout->addWidget(magnifierExecuteButton);

	const bool initialCameraZoom =
		config && obs_data_has_user_value(config, "magnifier_camera_zoom") &&
		obs_data_get_bool(config, "magnifier_camera_zoom");
	magnifierCameraZoom.store(initialCameraZoom);
	magnifierCameraZoomAction = new QAction(
		CreateMagnifierCameraZoomIcon(initialCameraZoom),
		QString::fromUtf8(obs_module_text("MagnifierCameraZoom")), this);
	magnifierCameraZoomAction->setCheckable(true);
	magnifierCameraZoomAction->setChecked(initialCameraZoom);
	magnifierCameraZoomAction->setToolTip(QString::fromUtf8(obs_module_text("MagnifierCameraZoomTooltip")));
	connect(magnifierCameraZoomAction, &QAction::toggled, [this](bool enabled) {
		magnifierCameraZoom.store(enabled);
		magnifierCameraZoomAction->setIcon(CreateMagnifierCameraZoomIcon(enabled));
		if (config)
			obs_data_set_bool(config, "magnifier_camera_zoom", enabled);
		UpdateMagnifierOutput();
		preview->update();
	});
	magnifierCameraZoomButton = new QToolButton(magnifierToolbar);
	magnifierCameraZoomButton->setDefaultAction(magnifierCameraZoomAction);
	magnifierCameraZoomButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	magnifierCameraZoomButton->setIconSize(QSize(16, 16));
	magLayout->addWidget(magnifierCameraZoomButton);

	const bool initialSpotlight =
		config && obs_data_has_user_value(config, "magnifier_spotlight") &&
		obs_data_get_bool(config, "magnifier_spotlight");
	magnifierSpotlight.store(initialSpotlight);
	magnifierSpotlightAction = new QAction(
		CreateMagnifierSpotlightIcon(initialSpotlight),
		QString::fromUtf8(obs_module_text("MagnifierSpotlight")), this);
	magnifierSpotlightAction->setCheckable(true);
	magnifierSpotlightAction->setChecked(initialSpotlight);
	magnifierSpotlightAction->setToolTip(QString::fromUtf8(obs_module_text("MagnifierSpotlightTooltip")));
	connect(magnifierSpotlightAction, &QAction::toggled, [this](bool enabled) {
		magnifierSpotlight.store(enabled);
		magnifierSpotlightAction->setIcon(CreateMagnifierSpotlightIcon(enabled));
		if (config)
			obs_data_set_bool(config, "magnifier_spotlight", enabled);
	});
	magnifierSpotlightButton = new QToolButton(magnifierToolbar);
	magnifierSpotlightButton->setDefaultAction(magnifierSpotlightAction);
	magnifierSpotlightButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
	magnifierSpotlightButton->setIconSize(QSize(16, 16));
	magLayout->addWidget(magnifierSpotlightButton);

	UpdateMagnifierToolbarVisibility();

	connect(toolCombo, &QComboBox::currentIndexChanged, [this] {
		int tool = toolCombo->currentData().toInt();
		if (tool == TOOL_IMAGE || tool == TOOL_STAMP) {
			colorAction->setVisible(false);
			imageAction->setVisible(true);
		} else {
			imageAction->setVisible(false);
			colorAction->setVisible(true);
		}
		if (!draw_source) {
			return;
		}
		obs_data_t *settings = obs_source_get_settings(draw_source);
		if (obs_data_get_int(settings, "tool") != tool) {
			obs_data_set_int(settings, "tool", tool);
			obs_source_update(draw_source, settings);
		}
		obs_data_release(settings);
		obs_source_t *scene_source = obs_frontend_get_current_scene();
		if (!scene_source) {
			return;
		}
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		obs_source_release(scene_source);
		if (!scene) {
			return;
		}

		obs_scene_enum_items(scene, scene_tool, &tool);
	});
	toolbar->addWidget(toolCombo);
	colorAction = toolbar->addAction(QString::fromUtf8(obs_module_text("ToolColor")), [this] {
		if (!draw_source) {
			return;
		}
		obs_data_t *settings = obs_source_get_settings(draw_source);
		QColor color = color_from_int(obs_data_get_int(settings, "tool_color"));
		obs_data_release(settings);
		color = QColorDialog::getColor(color, this, QString::fromUtf8(obs_module_text("ToolColor")));
		if (!color.isValid()) {
			return;
		}
		if (!draw_source) {
			return;
		}
		long long longColor = color_to_int(color);
		settings = obs_source_get_settings(draw_source);
		if (obs_data_get_int(settings, "tool_color") != longColor) {
			obs_data_set_int(settings, "tool_color", longColor);
			obs_source_update(draw_source, settings);
		}
		obs_data_release(settings);
		obs_source_t *scene_source = obs_frontend_get_current_scene();
		if (!scene_source) {
			return;
		}
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		obs_source_release(scene_source);
		if (!scene) {
			return;
		}

		obs_scene_enum_items(scene, scene_tool_color, &longColor);
	});
	imageAction = toolbar->addAction(QString::fromUtf8(obs_module_text("ToolImage")), [this] {
		if (!draw_source) {
			return;
		}
		obs_data_t *settings = obs_source_get_settings(draw_source);
		const char *path = obs_data_get_string(settings, "tool_image_file");
		obs_data_release(settings);
		QString fileName = QFileDialog::getOpenFileName(this, QString::fromUtf8(obs_module_text("ToolImage")),
								QString::fromUtf8(path), image_filter);
		if (fileName.isEmpty()) {
			return;
		}
		if (!draw_source) {
			return;
		}
		settings = obs_data_create();
		obs_data_set_string(settings, "tool_image_file", fileName.toUtf8().constData());
		obs_source_update(draw_source, settings);
		obs_data_release(settings);
		obs_source_t *scene_source = obs_frontend_get_current_scene();
		if (!scene_source) {
			return;
		}
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		obs_source_release(scene_source);
		if (!scene) {
			return;
		}
		obs_scene_enum_items(scene, scene_tool_image, (void *)fileName.toUtf8().constData());
	});
	imageAction->setVisible(false);
	toolSizeSpin = new QDoubleSpinBox;
	toolSizeSpin->setRange(0.0, 1000.0);
	toolSizeSpin->setSuffix("px");
	connect(toolSizeSpin, &QDoubleSpinBox::valueChanged, [this] {
		double size = toolSizeSpin->value();
		if (draw_source) {

			obs_data_t *settings = obs_source_get_settings(draw_source);
			if (abs(obs_data_get_double(settings, "tool_size") - size) > 0.1) {
				obs_data_set_double(settings, "tool_size", size);
				obs_source_update(draw_source, settings);
			}
			obs_data_release(settings);
		}

		obs_source_t *scene_source = obs_frontend_get_current_scene();
		if (!scene_source) {
			return;
		}
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		obs_source_release(scene_source);
		if (!scene) {
			return;
		}

		obs_scene_enum_items(scene, scene_tool_size, &size);
	});

	toolbar->addWidget(toolSizeSpin);

	alphaSpin = new QDoubleSpinBox;
	alphaSpin->setRange(0.0, 100.0);
	alphaSpin->setSuffix("%");
	alphaSpin->setValue(50.0);
	toolbar->addWidget(alphaSpin);

	eraseCheckbox = new QCheckBox(QString::fromUtf8(obs_module_text("Erase")));
	toolbar->addWidget(eraseCheckbox);

	auto alphaChange = [this] {
		if (!draw_source) {
			return;
		}

		double alpha = eraseCheckbox->isChecked() ? -100.0 : alphaSpin->value();
		obs_data_t *settings = obs_source_get_settings(draw_source);
		if (abs(obs_data_get_double(settings, "tool_alpha") - alpha) > 0.1) {
			obs_data_set_double(settings, "tool_alpha", alpha);
			obs_source_update(draw_source, settings);
		}
		obs_data_release(settings);

		obs_source_t *scene_source = obs_frontend_get_current_scene();
		if (!scene_source) {
			return;
		}
		obs_scene_t *scene = obs_scene_from_source(scene_source);
		obs_source_release(scene_source);
		if (!scene) {
			return;
		}

		obs_scene_enum_items(scene, scene_tool_alpha, &alpha);
	};

	connect(alphaSpin, &QDoubleSpinBox::valueChanged, alphaChange);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
	connect(eraseCheckbox, &QCheckBox::checkStateChanged, alphaChange);
#else
	connect(eraseCheckbox, &QCheckBox::stateChanged, alphaChange);
#endif

	toolbar->addSeparator();
	clearAction = toolbar->addAction(QString::fromUtf8(obs_module_text("Clear")), [this] { ClearDraw(); });

	// Set object names for theming support
	if (auto *colorButton = toolbar->widgetForAction(colorAction)) {
		colorButton->setObjectName(QStringLiteral("drawColorButton"));
	}
	if (auto *clearButton = toolbar->widgetForAction(clearAction)) {
		clearButton->setObjectName(QStringLiteral("drawClearButton"));
	}

	preview->setObjectName(QStringLiteral("preview"));
	preview->setMinimumSize(QSize(24, 24));
	QSizePolicy sizePolicy1(QSizePolicy::Expanding, QSizePolicy::Expanding);
	sizePolicy1.setHorizontalStretch(0);
	sizePolicy1.setVerticalStretch(0);
	sizePolicy1.setHeightForWidth(preview->sizePolicy().hasHeightForWidth());
	preview->setSizePolicy(sizePolicy1);

	preview->setMouseTracking(true);
	preview->setFocusPolicy(Qt::StrongFocus);
	preview->installEventFilter(eventFilter);

	preview->show();
	connect(preview, &OBSQTDisplay::DisplayCreated,
		[this]() { obs_display_add_draw_callback(preview->GetDisplay(), DrawPreview, this); });

	if (magnifierToolbar)
		ml->addWidget(magnifierToolbar);
	ml->addWidget(preview);

	QAction *action = new QAction(this);
	action->setShortcut(Qt::Key_Escape);
	addAction(action);
	connect(action, SIGNAL(triggered()), this, SLOT(EscapeTriggered()));

	obs_frontend_add_event_callback(frontend_event, this);
}

DrawDock::~DrawDock()
{
	obs_frontend_remove_event_callback(frontend_event, this);
	obs_remove_tick_callback(MagnifierTick, this);
	obs_remove_main_rendered_callback(DrawMagnifierOutput, this);
	if (signal_handler_t *sh = obs_get_signal_handler()) {
		signal_handler_disconnect(sh, "source_create", source_create, this);
		signal_handler_disconnect(sh, "source_transition_start", source_transition_start, this);
		signal_handler_disconnect(sh, "video_reset", video_reset, this);
	}
	if (clearHotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(clearHotkey);
	}
	if (showHideHotkey != OBS_INVALID_HOTKEY_PAIR_ID) {
		obs_hotkey_pair_unregister(showHideHotkey);
	}
	if (magnifierToggleHotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(magnifierToggleHotkey);
	}
	if (magnifierShapeHotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(magnifierShapeHotkey);
	}
	if (magnifierExecuteHotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(magnifierExecuteHotkey);
	}
	if (magnifierCameraZoomHotkey != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(magnifierCameraZoomHotkey);
	}
	for (auto i = favoriteToolHotkeys.begin(); i != favoriteToolHotkeys.end(); i++) {
		obs_hotkey_unregister(i->first);
	}
	favoriteToolHotkeys.clear();
	DestroyDrawSource();
	delete eventFilter;
	obs_enter_graphics();
	gs_vertexbuffer_destroy(box);
	if (magnifierEffect)
		gs_effect_destroy(magnifierEffect);
	if (magnifierSourceTexture)
		gs_texture_destroy(magnifierSourceTexture);
	if (magnifierMaskTexture)
		gs_texture_destroy(magnifierMaskTexture);
	if (magnifierBadgeTexture)
		gs_texture_destroy(magnifierBadgeTexture);
	obs_leave_graphics();
	obs_data_release(config);
}

static inline void GetScaleAndCenterPos(int baseCX, int baseCY, int windowCX, int windowCY, int &x, int &y, float &scale)
{
	double windowAspect, baseAspect;
	int newCX, newCY;

	windowAspect = double(windowCX) / double(windowCY);
	baseAspect = double(baseCX) / double(baseCY);

	if (windowAspect > baseAspect) {
		scale = float(windowCY) / float(baseCY);
		newCX = int(double(windowCY) * baseAspect);
		newCY = windowCY;
	} else {
		scale = float(windowCX) / float(baseCX);
		newCX = windowCX;
		newCY = int(float(windowCX) / baseAspect);
	}

	x = windowCX / 2 - newCX / 2;
	y = windowCY / 2 - newCY / 2;
}

void DrawDock::GetCanvasDimensions(uint32_t &width, uint32_t &height) const
{
	struct obs_video_info ovi = {};
	if (obs_get_video_info(&ovi) && ovi.base_width > 0 && ovi.base_height > 0) {
		width = ovi.base_width;
		height = ovi.base_height;
		return;
	}
	obs_source_t *programScene = obs_frontend_get_current_scene();
	if (programScene) {
		const uint32_t sceneW = obs_source_get_width(programScene);
		const uint32_t sceneH = obs_source_get_height(programScene);
		obs_source_release(programScene);
		if (sceneW > 0 && sceneH > 0) {
			width = sceneW;
			height = sceneH;
			return;
		}
	}
	width = draw_source ? obs_source_get_width(draw_source) : 0;
	height = draw_source ? obs_source_get_height(draw_source) : 0;
	if (!width)
		width = 1;
	if (!height)
		height = 1;
}

bool DrawDock::GetMagnifierRelativeXY(int mouseX, int mouseY, int &relX, int &relY, bool clampToBounds)
{
	const float pixelRatio = preview->devicePixelRatioF();
	const float mouseXscaled = float(mouseX) * pixelRatio;
	const float mouseYscaled = float(mouseY) * pixelRatio;
	const QSize size = preview->size() * pixelRatio;
	if (size.width() <= 0 || size.height() <= 0)
		return false;

	uint32_t sourceCX = 1;
	uint32_t sourceCY = 1;
	GetCanvasDimensions(sourceCX, sourceCY);

	int centerX = 0;
	int centerY = 0;
	float scale = 1.0f;
	GetScaleAndCenterPos(int(sourceCX), int(sourceCY), size.width(), size.height(), centerX, centerY, scale);

	const float newCX = scale * float(sourceCX);
	const float newCY = scale * float(sourceCY);
	const float extraCx = (zoom - 1.0f) * newCX;
	const float extraCy = (zoom - 1.0f) * newCY;
	const float vpX = float(centerX) - extraCx * scrollX;
	const float vpY = float(centerY) - extraCy * scrollY;
	const float effectiveScale = (std::max)(scale * zoom, 0.0001f);

	const float rawX = (mouseXscaled - vpX) / effectiveScale;
	const float rawY = (mouseYscaled - vpY) / effectiveScale;
	const int ix = int(std::lround(rawX));
	const int iy = int(std::lround(rawY));

	if (clampToBounds) {
		relX = ClampMagnifierCoord(ix, 0, int(sourceCX));
		relY = ClampMagnifierCoord(iy, 0, int(sourceCY));
		return true;
	}

	if (rawX < 0.0f || rawX > float(sourceCX) || rawY < 0.0f || rawY > float(sourceCY))
		return false;

	relX = ClampMagnifierCoord(ix, 0, int(sourceCX));
	relY = ClampMagnifierCoord(iy, 0, int(sourceCY));
	return true;
}

int DrawDock::GetMagnifierHandleTolerance() const
{
	const float pixelRatio = preview->devicePixelRatioF();
	const QSize size = preview->size() * pixelRatio;
	if (size.width() <= 0 || size.height() <= 0)
		return 12;

	uint32_t sourceCX = 1;
	uint32_t sourceCY = 1;
	GetCanvasDimensions(sourceCX, sourceCY);

	int centerX = 0;
	int centerY = 0;
	float scale = 1.0f;
	GetScaleAndCenterPos(int(sourceCX), int(sourceCY), size.width(), size.height(), centerX, centerY, scale);
	const float effectiveScale = (std::max)(scale * zoom, 0.001f);
	return (std::max)(int(std::lround((9.0f * pixelRatio) / effectiveScale)), 4);
}

void DrawDock::UpdateMagnifierHoverCursor(int sourceX, int sourceY, bool inBounds)
{
	const int shape = magnifierShapeCombo ? ClampMagnifierShape(magnifierShapeCombo->currentData().toInt())
					      : MAGNIFIER_SHAPE_RECTANGLE;
	if (!magnifierSelecting || shape == MAGNIFIER_SHAPE_FULLSCREEN) {
		preview->unsetCursor();
		return;
	}
	if (!inBounds || !hasMagnifierRegion) {
		preview->setCursor(Qt::CrossCursor);
		return;
	}
	const MagnifierRect rect{magnifierRegion.left(), magnifierRegion.top(),
				 magnifierRegion.left() + magnifierRegion.width(),
				 magnifierRegion.top() + magnifierRegion.height()};
	const MagnifierDragMode mode = HitTestMagnifierRegion(rect, sourceX, sourceY, GetMagnifierHandleTolerance());
	switch (mode) {
	case MAGNIFIER_DRAG_RESIZE_TL:
	case MAGNIFIER_DRAG_RESIZE_BR:
		preview->setCursor(Qt::SizeFDiagCursor);
		break;
	case MAGNIFIER_DRAG_RESIZE_TR:
	case MAGNIFIER_DRAG_RESIZE_BL:
		preview->setCursor(Qt::SizeBDiagCursor);
		break;
	case MAGNIFIER_DRAG_RESIZE_T:
	case MAGNIFIER_DRAG_RESIZE_B:
		preview->setCursor(Qt::SizeVerCursor);
		break;
	case MAGNIFIER_DRAG_RESIZE_L:
	case MAGNIFIER_DRAG_RESIZE_R:
		preview->setCursor(Qt::SizeHorCursor);
		break;
	case MAGNIFIER_DRAG_MOVE:
		preview->setCursor(Qt::SizeAllCursor);
		break;
	default:
		preview->setCursor(Qt::CrossCursor);
		break;
	}
}

void DrawDock::RebuildFreehandMaskTexture()
{
	if (magnifierFreehandNormPoints.size() < 3)
		return;

	constexpr int kMaskSize = 512;
	QImage img(kMaskSize, kMaskSize, QImage::Format_RGBA8888);
	img.fill(Qt::transparent);

	QPainter painter(&img);
	painter.setRenderHint(QPainter::Antialiasing, true);
	QPainterPath path;
	path.moveTo(magnifierFreehandNormPoints[0].x() * kMaskSize, magnifierFreehandNormPoints[0].y() * kMaskSize);
	for (size_t i = 1; i < magnifierFreehandNormPoints.size(); ++i) {
		path.lineTo(magnifierFreehandNormPoints[i].x() * kMaskSize,
			    magnifierFreehandNormPoints[i].y() * kMaskSize);
	}
	path.closeSubpath();
	painter.fillPath(path, QColor(255, 255, 255, 255));
	painter.end();

	const uint8_t *bits = img.constBits();
	obs_enter_graphics();
	if (magnifierMaskTexture)
		gs_texture_destroy(magnifierMaskTexture);
	magnifierMaskTexture = gs_texture_create(kMaskSize, kMaskSize, GS_RGBA, 1, &bits, 0);
	obs_leave_graphics();
}

void DrawDock::UpdateMagnifierBadgeTexture()
{
	if (!magnifierShapeCombo || !magnificationSpin)
		return;

	const QString badgeText =
		QString("%1 · %2%3")
			.arg(magnifierShapeCombo->currentText(),
			     QString::number(magnificationSpin->value(), 'f', 2),
			     QString::fromUtf8(obs_module_text("MagnificationSuffix")));

	if (magnifierBadgeTexture && magnifierBadgeCachedText == badgeText)
		return;

	QFont font;
	font.setPixelSize(18);
	font.setBold(true);
	QFontMetrics fm(font);
	const int bw = (std::max)(fm.horizontalAdvance(badgeText) + 22, 64);
	const int bh = 30;

	QImage img(bw, bh, QImage::Format_RGBA8888_Premultiplied);
	img.fill(Qt::transparent);

	QPainter painter(&img);
	painter.setRenderHint(QPainter::Antialiasing, true);
	painter.setRenderHint(QPainter::TextAntialiasing, true);
	painter.setPen(QPen(QColor(255, 95, 25, 240), 2.0));
	painter.setBrush(QColor(18, 18, 22, 220));
	painter.drawRoundedRect(QRectF(1.0, 1.0, bw - 2.0, bh - 2.0), 6.0, 6.0);
	painter.setFont(font);
	painter.setPen(QColor(255, 255, 255, 255));
	painter.drawText(QRect(0, 0, bw, bh), Qt::AlignCenter, badgeText);
	painter.end();

	const uint8_t *bits = img.constBits();
	obs_enter_graphics();
	if (magnifierBadgeTexture)
		gs_texture_destroy(magnifierBadgeTexture);
	magnifierBadgeTexture = gs_texture_create(uint32_t(bw), uint32_t(bh), GS_RGBA, 1, &bits, 0);
	magnifierBadgeWidth = uint32_t(bw);
	magnifierBadgeHeight = uint32_t(bh);
	magnifierBadgeCachedText = badgeText;
	obs_leave_graphics();
}

void DrawDock::ResetMagnifierImmediateForTransition()
{
	magnifierZoom.store(1.0f);
	magnifierTargetZoom.store(1.0f);
	magnifierUnzoomedValid = false;

	magnifierDragging = false;
	magnifierDragMode = MAGNIFIER_DRAG_NONE;
	hasMagnifierRegion = false;
	magnifierExecuting = false;
	magnifierRegion = QRect();
	magnifierDraftRegion = QRect();
	magnifierFreehandDraftPoints.clear();
	magnifierFreehandNormPoints.clear();

	if (magnifierExecuteAction) {
		magnifierExecuteAction->blockSignals(true);
		magnifierExecuteAction->setChecked(false);
		magnifierExecuteAction->setEnabled(false);
		magnifierExecuteAction->setText(QString::fromUtf8(obs_module_text("MagnifierExecute")));
		magnifierExecuteAction->setIcon(CreateMagnifierExecuteIcon(false));
		magnifierExecuteAction->blockSignals(false);
	}

	if (magnifierAction) {
		magnifierAction->blockSignals(true);
		magnifierAction->setChecked(false);
		magnifierAction->setIcon(CreateMagnifierIcon(false));
		magnifierAction->blockSignals(false);
	}
	magnifierSelecting = false;
	UpdateMagnifierToolbarVisibility();
	if (preview) {
		preview->unsetCursor();
		preview->update();
	}
}

void DrawDock::UpdateMagnifierToolbarVisibility()
{
	if (magnifierToolbar)
		magnifierToolbar->setVisible(true);
}

QIcon DrawDock::CreateMagnifierIcon(bool active) const
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing, true);
	const QColor fg = active ? palette().highlightedText().color() : palette().buttonText().color();
	painter.setPen(QPen(fg, 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(Qt::NoBrush);

	// Lens circle
	painter.drawEllipse(QRectF(4.5, 4.5, 16.0, 16.0));
	// Plus inside lens
	painter.setPen(QPen(fg, 2.2, Qt::SolidLine, Qt::RoundCap));
	painter.drawLine(QPointF(12.5, 9.0), QPointF(12.5, 16.0));
	painter.drawLine(QPointF(9.0, 12.5), QPointF(16.0, 12.5));
	// Handle
	painter.setPen(QPen(fg, 3.2, Qt::SolidLine, Qt::RoundCap));
	painter.drawLine(QPointF(18.5, 18.5), QPointF(27.0, 27.0));
	painter.end();
	return QIcon(pixmap);
}

QIcon DrawDock::CreateMagnifierExecuteIcon(bool executing) const
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing, true);
	const QColor fg = executing ? palette().highlightedText().color() : palette().buttonText().color();
	painter.setPen(Qt::NoPen);
	painter.setBrush(fg);

	if (executing) {
		painter.drawRoundedRect(QRectF(7.0, 7.0, 18.0, 18.0), 3.0, 3.0);
	} else {
		QPolygonF tri;
		tri << QPointF(8.0, 5.0) << QPointF(26.0, 16.0) << QPointF(8.0, 27.0);
		painter.drawPolygon(tri);
	}
	painter.end();
	return QIcon(pixmap);
}

QIcon DrawDock::CreateMagnifierCameraZoomIcon(bool active) const
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing, true);
	const QColor fg = active ? palette().highlightedText().color() : palette().buttonText().color();
	painter.setPen(QPen(fg, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(Qt::NoBrush);
	// Outer camera viewfinder brackets
	painter.drawLine(QPointF(4.0, 11.0), QPointF(4.0, 5.0));
	painter.drawLine(QPointF(4.0, 5.0), QPointF(10.0, 5.0));
	painter.drawLine(QPointF(22.0, 5.0), QPointF(28.0, 5.0));
	painter.drawLine(QPointF(28.0, 5.0), QPointF(28.0, 11.0));
	painter.drawLine(QPointF(4.0, 21.0), QPointF(4.0, 27.0));
	painter.drawLine(QPointF(4.0, 27.0), QPointF(10.0, 27.0));
	painter.drawLine(QPointF(22.0, 27.0), QPointF(28.0, 27.0));
	painter.drawLine(QPointF(28.0, 27.0), QPointF(28.0, 21.0));
	// Center target dot / focus box
	painter.drawRect(QRectF(12.0, 12.0, 8.0, 8.0));
	painter.end();
	return QIcon(pixmap);
}

QIcon DrawDock::CreateMagnifierSpotlightIcon(bool active) const
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing, true);
	const QColor fg = active ? palette().highlightedText().color() : palette().buttonText().color();
	painter.setPen(QPen(fg, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(Qt::NoBrush);
	painter.drawRoundedRect(QRectF(4.0, 6.0, 24.0, 20.0), 3.0, 3.0);
	painter.setPen(QPen(fg, 2.0));
	painter.drawEllipse(QRectF(10.0, 10.0, 12.0, 12.0));
	painter.end();
	return QIcon(pixmap);
}

QIcon DrawDock::CreateMagnifierShapeIcon(int shape) const
{
	QPixmap pixmap(32, 32);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setRenderHint(QPainter::Antialiasing, true);
	const QColor fg = palette().buttonText().color();
	painter.setPen(QPen(fg, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(Qt::NoBrush);

	switch (ClampMagnifierShape(shape)) {
	case MAGNIFIER_SHAPE_FULLSCREEN:
		painter.drawLine(QPointF(4.0, 11.0), QPointF(4.0, 5.0));
		painter.drawLine(QPointF(4.0, 5.0), QPointF(10.0, 5.0));
		painter.drawLine(QPointF(22.0, 5.0), QPointF(28.0, 5.0));
		painter.drawLine(QPointF(28.0, 5.0), QPointF(28.0, 11.0));
		painter.drawLine(QPointF(4.0, 21.0), QPointF(4.0, 27.0));
		painter.drawLine(QPointF(4.0, 27.0), QPointF(10.0, 27.0));
		painter.drawLine(QPointF(22.0, 27.0), QPointF(28.0, 27.0));
		painter.drawLine(QPointF(28.0, 27.0), QPointF(28.0, 21.0));
		break;
	case MAGNIFIER_SHAPE_RECTANGLE:
		painter.drawRect(QRectF(4.0, 7.0, 24.0, 18.0));
		break;
	case MAGNIFIER_SHAPE_ROUNDED_RECT:
		painter.drawRoundedRect(QRectF(4.0, 7.0, 24.0, 18.0), 5.0, 5.0);
		break;
	case MAGNIFIER_SHAPE_CIRCLE:
		painter.drawEllipse(QRectF(5.0, 5.0, 22.0, 22.0));
		break;
	case MAGNIFIER_SHAPE_ELLIPSE:
		painter.drawEllipse(QRectF(3.0, 8.0, 26.0, 16.0));
		break;
	case MAGNIFIER_SHAPE_CAPSULE:
		painter.drawRoundedRect(QRectF(3.0, 9.0, 26.0, 14.0), 7.0, 7.0);
		break;
	case MAGNIFIER_SHAPE_DIAMOND: {
		QPolygonF poly;
		poly << QPointF(16.0, 4.0) << QPointF(28.0, 16.0) << QPointF(16.0, 28.0) << QPointF(4.0, 16.0);
		painter.drawPolygon(poly);
		break;
	}
	case MAGNIFIER_SHAPE_HEXAGON: {
		QPolygonF poly;
		poly << QPointF(10.0, 5.0) << QPointF(22.0, 5.0) << QPointF(28.0, 16.0) << QPointF(22.0, 27.0)
		     << QPointF(10.0, 27.0) << QPointF(4.0, 16.0);
		painter.drawPolygon(poly);
		break;
	}
	case MAGNIFIER_SHAPE_FREEHAND: {
		QPainterPath path;
		path.moveTo(7.0, 12.0);
		path.cubicTo(11.0, 4.0, 23.0, 5.0, 26.0, 12.0);
		path.cubicTo(28.0, 19.0, 21.0, 28.0, 13.0, 25.0);
		path.cubicTo(7.0, 23.0, 4.0, 18.0, 7.0, 12.0);
		painter.drawPath(path);
		break;
	}
	default:
		painter.drawRect(QRectF(4.0, 7.0, 24.0, 18.0));
		break;
	}
	painter.end();
	return QIcon(pixmap);
}

void DrawDock::SyncMagnifierCanvasSize(uint32_t width, uint32_t height)
{
	if (!width || !height)
		return;
	if (hasMagnifierRegion && magnifierCanvasWidth > 0 && magnifierCanvasHeight > 0 &&
	    (magnifierCanvasWidth != width || magnifierCanvasHeight != height)) {
		MagnifierRect prevRect{magnifierRegion.left(), magnifierRegion.top(),
				       magnifierRegion.left() + magnifierRegion.width(),
				       magnifierRegion.top() + magnifierRegion.height()};
		const MagnifierRect scaled =
			ScaleMagnifierRect(prevRect, magnifierCanvasWidth, magnifierCanvasHeight, width, height);
		magnifierRegion = QRect(scaled.left, scaled.top, scaled.width(), scaled.height());
	}
	magnifierCanvasWidth = width;
	magnifierCanvasHeight = height;
	if (hasMagnifierRegion && magnifierAction && magnifierAction->isChecked())
		UpdateMagnifierOutput();
}

void DrawDock::DrawPreview(void *data, uint32_t cx, uint32_t cy)
{
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window) {
		return;
	}

	uint32_t sourceCX = 1;
	uint32_t sourceCY = 1;
	window->GetCanvasDimensions(sourceCX, sourceCY);

	int x, y;
	float scale;

	GetScaleAndCenterPos(sourceCX, sourceCY, cx, cy, x, y, scale);

	auto newCX = scale * float(sourceCX);
	auto newCY = scale * float(sourceCY);

	auto extraCx = (window->zoom - 1.0f) * newCX;
	auto extraCy = (window->zoom - 1.0f) * newCY;
	int newCx = newCX * window->zoom;
	int newCy = newCY * window->zoom;
	x -= extraCx * window->scrollX;
	y -= extraCy * window->scrollY;

	gs_viewport_push();
	gs_projection_push();

	gs_ortho(0.0f, newCx, 0.0f, newCy, -100.0f, 100.0f);
	gs_set_viewport(x, y, newCx, newCy);
	window->DrawBackdrop(newCx, newCy);

	const bool previous = gs_set_linear_srgb(true);

	gs_ortho(0.0f, float(sourceCX), 0.0f, float(sourceCY), -100.0f, 100.0f);
	gs_set_viewport(x, y, newCx, newCy);

	const bool useUnzoomedSnapshot = window->magnifierUnzoomedValid && window->magnifierZoom.load() > 1.001f &&
					 window->magnifierSourceTexture &&
					 gs_texture_get_width(window->magnifierSourceTexture) == sourceCX &&
					 gs_texture_get_height(window->magnifierSourceTexture) == sourceCY;
	if (useUnzoomedSnapshot) {
		const bool prevFbSrgb = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(true);
		gs_effect_t *defaultEffect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_eparam_t *imageParam = gs_effect_get_param_by_name(defaultEffect, "image");
		gs_eparam_t *multParam = gs_effect_get_param_by_name(defaultEffect, "multiplier");
		gs_effect_set_texture_srgb(imageParam, window->magnifierSourceTexture);
		if (multParam)
			gs_effect_set_float(multParam, 1.0f);
		gs_blend_state_push();
		gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		while (gs_effect_loop(defaultEffect, "Draw"))
			gs_draw_sprite(window->magnifierSourceTexture, 0, sourceCX, sourceCY);
		gs_blend_state_pop();
		gs_enable_framebuffer_srgb(prevFbSrgb);
	} else if (obs_get_main_texture()) {
		obs_render_main_texture();
	} else {
		obs_source_t *programScene = obs_frontend_get_current_scene();
		if (programScene) {
			obs_source_video_render(programScene);
			obs_source_release(programScene);
		}
		if (window->draw_source)
			obs_source_video_render(window->draw_source);
	}

	QRect activeGuideRegion;
	const int shapeType = window->magnifierShapeCombo
				      ? ClampMagnifierShape(window->magnifierShapeCombo->currentData().toInt())
				      : MAGNIFIER_SHAPE_RECTANGLE;
	const bool showSelectionOverlay =
		window->magnifierAction && window->magnifierAction->isChecked() &&
		shapeType != MAGNIFIER_SHAPE_FULLSCREEN;
	const bool isCreatingFreehand = showSelectionOverlay && window->magnifierDragging &&
					window->magnifierDragMode == MAGNIFIER_DRAG_CREATE &&
					shapeType == MAGNIFIER_SHAPE_FREEHAND &&
					window->magnifierFreehandDraftPoints.size() >= 2;
	if (showSelectionOverlay) {
		if (window->magnifierDragging && window->magnifierDragMode == MAGNIFIER_DRAG_CREATE &&
		    window->magnifierDraftRegion.width() >= 2 && window->magnifierDraftRegion.height() >= 2) {
			activeGuideRegion = window->magnifierDraftRegion;
		} else if (window->hasMagnifierRegion && window->magnifierRegion.width() >= 2 &&
			   window->magnifierRegion.height() >= 2) {
			activeGuideRegion = window->magnifierRegion;
		}
	}

	auto drawThickOutline = [](const std::vector<QPointF> &pts, bool closed, float thickness) {
		if (pts.size() < 2)
			return;
		const size_t segCount = closed ? pts.size() : (pts.size() - 1);
		const float halfT = thickness * 0.5f;
		gs_render_start(true);
		for (size_t i = 0; i < segCount; ++i) {
			const QPointF &p0 = pts[i];
			const QPointF &p1 = pts[(i + 1) % pts.size()];
			const float dx = float(p1.x() - p0.x());
			const float dy = float(p1.y() - p0.y());
			const float len = std::hypot(dx, dy);
			if (len < 0.001f)
				continue;
			const float ux = dx / len;
			const float uy = dy / len;
			const float nx = -uy * halfT;
			const float ny = ux * halfT;
			const float ext = halfT * 0.4f;
			const float ax = float(p0.x()) - ux * ext;
			const float ay = float(p0.y()) - uy * ext;
			const float bx = float(p1.x()) + ux * ext;
			const float by = float(p1.y()) + uy * ext;

			gs_vertex2f(ax + nx, ay + ny);
			gs_vertex2f(ax - nx, ay - ny);
			gs_vertex2f(bx + nx, by + ny);

			gs_vertex2f(bx + nx, by + ny);
			gs_vertex2f(ax - nx, ay - ny);
			gs_vertex2f(bx - nx, by - ny);
		}
		gs_render_stop(GS_TRIS);
	};

	const float effectiveScale = (std::max)(scale * window->zoom, 0.001f);
	const float border = (std::max)(2.5f / effectiveScale, 1.0f);

	if (isCreatingFreehand || (activeGuideRegion.width() >= 2 && activeGuideRegion.height() >= 2)) {
		gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
		gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
		gs_technique_t *technique = gs_effect_get_technique(solid, "Solid");

		const float left = float(activeGuideRegion.left());
		const float top = float(activeGuideRegion.top());
		const float right = float(activeGuideRegion.left() + activeGuideRegion.width());
		const float bottom = float(activeGuideRegion.top() + activeGuideRegion.height());

		gs_blend_state_push();
		gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);

		// 1. Shape selection outline (dock-only, shown only while actively dragging)
		vec4 selectionColor;
		vec4_set(&selectionColor, 1.0f, 0.28f, 0.06f, 1.0f);
		gs_effect_set_vec4(color, &selectionColor);
		gs_technique_begin(technique);
		gs_technique_begin_pass(technique, 0);
		gs_matrix_push();
		gs_matrix_identity();

		if (isCreatingFreehand) {
			std::vector<QPointF> pts;
			pts.reserve(window->magnifierFreehandDraftPoints.size());
			for (const QPoint &pt : window->magnifierFreehandDraftPoints)
				pts.emplace_back(double(pt.x()), double(pt.y()));
			drawThickOutline(pts, true, border);
		} else {
			const float centerX = (left + right) * 0.5f;
			const float centerY = (top + bottom) * 0.5f;
			const float halfW = (right - left) * 0.5f;
			const float halfH = (bottom - top) * 0.5f;
			constexpr float pi = 3.14159265358979323846f;
			std::vector<QPointF> pts;

			if (shapeType == MAGNIFIER_SHAPE_RECTANGLE) {
				pts = {QPointF(left, top), QPointF(right, top), QPointF(right, bottom),
				       QPointF(left, bottom)};
			} else if (shapeType == MAGNIFIER_SHAPE_ROUNDED_RECT) {
				const float r = (std::min)(halfW, halfH) * 0.28f;
				const QPointF corners[4] = {
					QPointF(right - r, bottom - r),
					QPointF(left + r, bottom - r),
					QPointF(left + r, top + r),
					QPointF(right - r, top + r),
				};
				for (int c = 0; c < 4; ++c) {
					const float baseAngle = float(c) * (pi * 0.5f);
					for (int s = 0; s <= 12; ++s) {
						const float a = baseAngle + (pi * 0.5f) * float(s) / 12.0f;
						pts.emplace_back(corners[c].x() + r * std::cos(a),
								 corners[c].y() + r * std::sin(a));
					}
				}
			} else if (shapeType == MAGNIFIER_SHAPE_CIRCLE) {
				const float r = (std::min)(halfW, halfH);
				for (int i = 0; i < 96; ++i) {
					const float a = 2.0f * pi * float(i) / 96.0f;
					pts.emplace_back(centerX + r * std::cos(a), centerY + r * std::sin(a));
				}
			} else if (shapeType == MAGNIFIER_SHAPE_ELLIPSE) {
				for (int i = 0; i < 96; ++i) {
					const float a = 2.0f * pi * float(i) / 96.0f;
					pts.emplace_back(centerX + halfW * std::cos(a), centerY + halfH * std::sin(a));
				}
			} else if (shapeType == MAGNIFIER_SHAPE_CAPSULE) {
				if (halfW >= halfH) {
					const float r = halfH;
					const float leftCapX = left + r;
					const float rightCapX = right - r;
					for (int i = 0; i <= 40; ++i) {
						const float a = -pi * 0.5f + pi * float(i) / 40.0f;
						pts.emplace_back(rightCapX + r * std::cos(a),
								 centerY + r * std::sin(a));
					}
					for (int i = 0; i <= 40; ++i) {
						const float a = pi * 0.5f + pi * float(i) / 40.0f;
						pts.emplace_back(leftCapX + r * std::cos(a),
								 centerY + r * std::sin(a));
					}
				} else {
					const float r = halfW;
					const float topCapY = top + r;
					const float bottomCapY = bottom - r;
					for (int i = 0; i <= 40; ++i) {
						const float a = pi * float(i) / 40.0f;
						pts.emplace_back(centerX + r * std::cos(a),
								 bottomCapY + r * std::sin(a));
					}
					for (int i = 0; i <= 40; ++i) {
						const float a = pi + pi * float(i) / 40.0f;
						pts.emplace_back(centerX + r * std::cos(a), topCapY + r * std::sin(a));
					}
				}
			} else if (shapeType == MAGNIFIER_SHAPE_DIAMOND) {
				pts = {QPointF(centerX, top), QPointF(right, centerY), QPointF(centerX, bottom),
				       QPointF(left, centerY)};
			} else if (shapeType == MAGNIFIER_SHAPE_HEXAGON) {
				pts = {QPointF(left + halfW * 0.5f, top),    QPointF(right - halfW * 0.5f, top),
				       QPointF(right, centerY),              QPointF(right - halfW * 0.5f, bottom),
				       QPointF(left + halfW * 0.5f, bottom), QPointF(left, centerY)};
			} else if (shapeType == MAGNIFIER_SHAPE_FREEHAND &&
				   window->magnifierFreehandNormPoints.size() >= 3) {
				const float w = right - left;
				const float h = bottom - top;
				pts.reserve(window->magnifierFreehandNormPoints.size());
				for (const QPointF &np : window->magnifierFreehandNormPoints)
					pts.emplace_back(left + np.x() * w, top + np.y() * h);
			} else {
				pts = {QPointF(left, top), QPointF(right, top), QPointF(right, bottom),
				       QPointF(left, bottom)};
			}
			drawThickOutline(pts, true, border);

			// 3. Resize handles on committed selection
			if (window->hasMagnifierRegion &&
			    !(window->magnifierDragging && window->magnifierDragMode == MAGNIFIER_DRAG_CREATE)) {
				const float handleSize = (std::max)(7.0f / effectiveScale, border * 2.2f);
				const float halfHandle = handleSize * 0.5f;
				const QPointF handles[8] = {
					QPointF(left, top),     QPointF(centerX, top),    QPointF(right, top),
					QPointF(right, centerY), QPointF(right, bottom),   QPointF(centerX, bottom),
					QPointF(left, bottom),  QPointF(left, centerY),
				};
				gs_load_vertexbuffer(window->box);
				for (const QPointF &hp : handles) {
					gs_matrix_push();
					gs_matrix_translate3f(float(hp.x()) - halfHandle, float(hp.y()) - halfHandle,
							      0.0f);
					gs_matrix_scale3f(handleSize, handleSize, 1.0f);
					gs_draw(GS_TRISTRIP, 0, 0);
					gs_matrix_pop();
				}
				gs_load_vertexbuffer(nullptr);
			}
		}

		gs_matrix_pop();
		gs_technique_end_pass(technique);
		gs_technique_end(technique);

		// 4. Dock-only magnification & shape badge
		if (window->magnifierBadgeTexture && activeGuideRegion.width() >= 2 &&
		    activeGuideRegion.height() >= 2) {
			const float badgeW = float(window->magnifierBadgeWidth) / effectiveScale;
			const float badgeH = float(window->magnifierBadgeHeight) / effectiveScale;
			const float pad = 5.0f / effectiveScale;
			const float badgeX = std::clamp(left, 0.0f, (std::max)(0.0f, float(sourceCX) - badgeW));
			const float badgeY = (top >= badgeH + pad) ? (top - badgeH - pad) : (top + pad);

			gs_effect_t *defaultEffect = obs_get_base_effect(OBS_EFFECT_PREMULTIPLIED_ALPHA);
			if (!defaultEffect)
				defaultEffect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
			gs_eparam_t *imgParam = gs_effect_get_param_by_name(defaultEffect, "image");
			gs_effect_set_texture(imgParam, window->magnifierBadgeTexture);
			gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
			gs_matrix_push();
			gs_matrix_identity();
			gs_matrix_translate3f(badgeX, badgeY, 0.0f);
			gs_matrix_scale3f(badgeW / float(window->magnifierBadgeWidth),
					  badgeH / float(window->magnifierBadgeHeight), 1.0f);
			while (gs_effect_loop(defaultEffect, "Draw"))
				gs_draw_sprite(window->magnifierBadgeTexture, 0, window->magnifierBadgeWidth,
					       window->magnifierBadgeHeight);
			gs_matrix_pop();
		}

		gs_blend_state_pop();
	}

	gs_set_linear_srgb(previous);
	gs_projection_pop();
	gs_viewport_pop();
}

void DrawDock::MagnifierTick(void *data, float seconds)
{
	auto *window = static_cast<DrawDock *>(data);
	if (!window)
		return;
	const float current = window->magnifierZoom.load();
	const float target = window->magnifierTargetZoom.load();
	const float speed = window->magnifierZoomSpeed.load();
	window->magnifierZoom.store(StepMagnifierZoom(current, target, speed, seconds));
}

void DrawDock::DrawMagnifierOutput(void *data)
{
	auto *window = static_cast<DrawDock *>(data);
	if (!window || !window->magnifierEffect)
		return;
	const float magnification = window->magnifierZoom.load();
	if (magnification <= 1.001f) {
		window->magnifierUnzoomedValid = false;
		return;
	}

	gs_texture_t *outputTexture = obs_get_main_texture();
	if (!outputTexture || gs_get_render_target() != outputTexture)
		return;
	const uint32_t width = gs_texture_get_width(outputTexture);
	const uint32_t height = gs_texture_get_height(outputTexture);
	if (!width || !height)
		return;

	const enum gs_color_format format = gs_texture_get_color_format(outputTexture);
	if (!window->magnifierSourceTexture || gs_texture_get_width(window->magnifierSourceTexture) != width ||
	    gs_texture_get_height(window->magnifierSourceTexture) != height ||
	    gs_texture_get_color_format(window->magnifierSourceTexture) != format) {
		if (window->magnifierSourceTexture)
			gs_texture_destroy(window->magnifierSourceTexture);
		window->magnifierSourceTexture = gs_texture_create(width, height, format, 1, nullptr, 0);
	}
	if (!window->magnifierSourceTexture) {
		window->magnifierUnzoomedValid = false;
		return;
	}

	gs_copy_texture(window->magnifierSourceTexture, outputTexture);
	window->magnifierUnzoomedValid = true;

	struct vec2 center;
	center.x = window->magnifierCenterX.load();
	center.y = window->magnifierCenterY.load();
	struct vec2 regionMin;
	regionMin.x = window->magnifierMinX.load();
	regionMin.y = window->magnifierMinY.load();
	struct vec2 regionMax;
	regionMax.x = window->magnifierMaxX.load();
	regionMax.y = window->magnifierMaxY.load();
	struct vec2 canvasSize;
	canvasSize.x = float(width);
	canvasSize.y = float(height);
	int shapeType = window->magnifierShapeType.load();
	if (shapeType == MAGNIFIER_SHAPE_FREEHAND && !window->magnifierMaskTexture)
		shapeType = MAGNIFIER_SHAPE_RECTANGLE;

	gs_viewport_push();
	gs_projection_push();
	gs_set_viewport(0, 0, width, height);
	gs_ortho(0.0f, (float)width, 0.0f, (float)height, -100.0f, 100.0f);

	const bool prevFbSrgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_blend_state_push();
	gs_reset_blend_state();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);

	gs_effect_set_texture_srgb(window->magnifierImageParam, window->magnifierSourceTexture);
	if (window->magnifierMaskParam) {
		gs_effect_set_texture(window->magnifierMaskParam, window->magnifierMaskTexture
									  ? window->magnifierMaskTexture
									  : window->magnifierSourceTexture);
	}
	gs_effect_set_vec2(window->magnifierCenterParam, &center);
	if (window->magnifierRegionMinParam)
		gs_effect_set_vec2(window->magnifierRegionMinParam, &regionMin);
	if (window->magnifierRegionMaxParam)
		gs_effect_set_vec2(window->magnifierRegionMaxParam, &regionMax);
	if (window->magnifierCanvasSizeParam)
		gs_effect_set_vec2(window->magnifierCanvasSizeParam, &canvasSize);
	gs_effect_set_float(window->magnifierFactorParam, magnification);
	if (window->magnifierShapeParam)
		gs_effect_set_int(window->magnifierShapeParam, shapeType);
	if (window->magnifierSpotlightParam)
		gs_effect_set_bool(window->magnifierSpotlightParam, window->magnifierSpotlight.load());
	if (window->magnifierCameraZoomParam)
		gs_effect_set_bool(window->magnifierCameraZoomParam, window->magnifierCameraZoomEffective.load());

	while (gs_effect_loop(window->magnifierEffect, "Draw"))
		gs_draw_sprite(window->magnifierSourceTexture, 0, width, height);

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(prevFbSrgb);
	gs_projection_pop();
	gs_viewport_pop();
}

bool DrawDock::GetSourceRelativeXY(int mouseX, int mouseY, int &relX, int &relY)
{
	float pixelRatio = devicePixelRatioF();

	int mouseXscaled = (int)roundf(mouseX * pixelRatio);
	int mouseYscaled = (int)roundf(mouseY * pixelRatio);

	QSize size = preview->size() * preview->devicePixelRatioF();

	uint32_t sourceCX = draw_source ? obs_source_get_width(draw_source) : 1;
	if (sourceCX <= 0) {
		sourceCX = 1;
	}
	uint32_t sourceCY = draw_source ? obs_source_get_height(draw_source) : 1;
	if (sourceCY <= 0) {
		sourceCY = 1;
	}

	int x, y;
	float scale;

	GetScaleAndCenterPos(sourceCX, sourceCY, size.width(), size.height(), x, y, scale);

	auto newCX = scale * float(sourceCX);
	auto newCY = scale * float(sourceCY);

	auto extraCx = (zoom - 1.0f) * newCX;
	auto extraCy = (zoom - 1.0f) * newCY;

	scale *= zoom;

	if (x > 0) {
		relX = int(float(mouseXscaled - x + extraCx * scrollX) / scale);
		relY = int(float(mouseYscaled + extraCy * scrollY) / scale);
	} else {
		relX = int(float(mouseXscaled + extraCx * scrollX) / scale);
		relY = int(float(mouseYscaled - y + extraCy * scrollY) / scale);
	}

	// Confirm mouse is inside the source
	if (relX < 0 || relX > int(sourceCX)) {
		return false;
	}
	if (relY < 0 || relY > int(sourceCY)) {
		return false;
	}

	return true;
}

static int TranslateQtKeyboardEventModifiers(QInputEvent *event, bool mouseEvent)
{
	int obsModifiers = INTERACT_NONE;

	if (event->modifiers().testFlag(Qt::ShiftModifier)) {
		obsModifiers |= INTERACT_SHIFT_KEY;
	}
	if (event->modifiers().testFlag(Qt::AltModifier)) {
		obsModifiers |= INTERACT_ALT_KEY;
	}
#ifdef __APPLE__
	// Mac: Meta = Control, Control = Command
	if (event->modifiers().testFlag(Qt::ControlModifier)) {
		obsModifiers |= INTERACT_COMMAND_KEY;
	}
	if (event->modifiers().testFlag(Qt::MetaModifier)) {
		obsModifiers |= INTERACT_CONTROL_KEY;
	}
#else
	// Handle windows key? Can a browser even trap that key?
	if (event->modifiers().testFlag(Qt::ControlModifier)) {
		obsModifiers |= INTERACT_CONTROL_KEY;
	}
#endif

	if (!mouseEvent) {
		if (event->modifiers().testFlag(Qt::KeypadModifier)) {
			obsModifiers |= INTERACT_IS_KEY_PAD;
		}
	}

	return obsModifiers;
}

static int TranslateQtMouseEventModifiers(QMouseEvent *event)
{
	int modifiers = TranslateQtKeyboardEventModifiers(event, true);

	if (event->buttons().testFlag(Qt::LeftButton)) {
		modifiers |= INTERACT_MOUSE_LEFT;
	}
	if (event->buttons().testFlag(Qt::MiddleButton)) {
		modifiers |= INTERACT_MOUSE_MIDDLE;
	}
	if (event->buttons().testFlag(Qt::RightButton)) {
		modifiers |= INTERACT_MOUSE_RIGHT;
	}

	return modifiers;
}

static bool CloseFloat(float a, float b, float epsilon = 0.01)
{
	using std::abs;
	return abs(a - b) <= epsilon;
}

struct click_event {
	int32_t x;
	int32_t y;
	uint32_t modifiers;
	int32_t button;
	bool mouseUp;
	uint32_t clickCount;
	obs_source_t *mouseTarget;
	obs_mouse_event mouseEvent;
};

static bool HandleSceneMouseClickEvent(obs_scene_t *scene, obs_sceneitem_t *item, void *data)
{
	UNUSED_PARAMETER(scene);
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source || (strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0 && !obs_source_is_group(source) &&
			!obs_source_is_scene(source))) {
		return true;
	}

	auto click_event = static_cast<struct click_event *>(data);

	matrix4 transform;
	matrix4 invTransform;
	vec3 transformedPos;
	vec3 pos3;
	vec3 pos3_;

	vec3_set(&pos3, click_event->x, click_event->y, 0.0f);

	obs_sceneitem_get_box_transform(item, &transform);

	matrix4_inv(&invTransform, &transform);
	vec3_transform(&transformedPos, &pos3, &invTransform);
	vec3_transform(&pos3_, &transformedPos, &transform);

	if (CloseFloat(pos3.x, pos3_.x) && CloseFloat(pos3.y, pos3_.y) && transformedPos.x >= 0.0f && transformedPos.x <= 1.0f &&
	    transformedPos.y >= 0.0f && transformedPos.y <= 1.0f) {
		if (obs_source_is_group(source) || obs_source_is_scene(source)) {
			obs_scene_t *ss = obs_scene_from_source(source);
			if (!ss) {
				ss = obs_group_from_source(source);
			}

			struct click_event ce{(int32_t)(transformedPos.x * obs_source_get_base_width(source)),
					      (int32_t)(transformedPos.y * obs_source_get_base_height(source)),
					      click_event->modifiers,
					      click_event->button,
					      click_event->mouseUp,
					      click_event->clickCount,
					      nullptr};
			obs_scene_enum_items(ss, HandleSceneMouseClickEvent, &ce);
			if (ce.mouseTarget) {
				click_event->mouseEvent.x = ce.mouseEvent.x;
				click_event->mouseEvent.y = ce.mouseEvent.y;
				click_event->mouseEvent.modifiers = ce.modifiers;
				click_event->mouseTarget = ce.mouseTarget;
				return false;
			}
		} else {
			click_event->mouseEvent.x = transformedPos.x * obs_source_get_base_width(source);
			click_event->mouseEvent.y = transformedPos.y * obs_source_get_base_height(source);
			click_event->mouseEvent.modifiers = click_event->modifiers;
			click_event->mouseTarget = source;
			return false;
		}
	}

	return true;
}

bool DrawDock::HandleMouseClickEvent(QMouseEvent *event)
{
	auto event_type = event->type();
	const bool mouseUp = event_type == QEvent::MouseButtonRelease;
	if (magnifierSelecting) {
		if (!magnifierDragging && event->button() == Qt::LeftButton &&
		    event->modifiers().testFlag(Qt::ControlModifier)) {
			if (!mouseUp) {
				scrollingFromX = event->pos().x();
				scrollingFromY = event->pos().y();
			}
			return true;
		}
		if (event->button() != Qt::LeftButton || event_type == QEvent::MouseButtonDblClick) {
			return true;
		}
		int sourceX = 0;
		int sourceY = 0;
		const int shape = magnifierShapeCombo ? ClampMagnifierShape(magnifierShapeCombo->currentData().toInt())
						      : MAGNIFIER_SHAPE_RECTANGLE;
		if (shape == MAGNIFIER_SHAPE_FULLSCREEN) {
			magnifierDragging = false;
			magnifierDragMode = MAGNIFIER_DRAG_NONE;
			return true;
		}
		if (!mouseUp) {
			if (GetMagnifierRelativeXY(event->pos().x(), event->pos().y(), sourceX, sourceY, false)) {
				magnifierStart = QPoint(sourceX, sourceY);
				magnifierDragMode = MAGNIFIER_DRAG_CREATE;
				if (hasMagnifierRegion) {
					const MagnifierRect cur{magnifierRegion.left(), magnifierRegion.top(),
								magnifierRegion.left() + magnifierRegion.width(),
								magnifierRegion.top() + magnifierRegion.height()};
					magnifierDragMode =
						HitTestMagnifierRegion(cur, sourceX, sourceY, GetMagnifierHandleTolerance());
					magnifierDragInitialRect = magnifierRegion;
				}
				if (magnifierDragMode == MAGNIFIER_DRAG_CREATE) {
					magnifierDraftRegion = QRect(sourceX, sourceY, 0, 0);
					magnifierFreehandDraftPoints.clear();
					if (shape == MAGNIFIER_SHAPE_FREEHAND)
						magnifierFreehandDraftPoints.push_back(QPoint(sourceX, sourceY));
				}
				magnifierDragging = true;
				UpdateMagnifierBadgeTexture();
				preview->update();
			}
			return true;
		}
		if (magnifierDragging &&
		    GetMagnifierRelativeXY(event->pos().x(), event->pos().y(), sourceX, sourceY, true)) {
			uint32_t canvasW = 1;
			uint32_t canvasH = 1;
			GetCanvasDimensions(canvasW, canvasH);
			const bool proportional =
				event->modifiers().testFlag(Qt::ShiftModifier) || ShapeForcesProportional(shape);
			if (magnifierDragMode == MAGNIFIER_DRAG_CREATE) {
				if (shape == MAGNIFIER_SHAPE_FREEHAND) {
					magnifierFreehandDraftPoints.push_back(QPoint(sourceX, sourceY));
					if (magnifierFreehandDraftPoints.size() >= 3) {
						int minX = magnifierFreehandDraftPoints[0].x();
						int maxX = minX;
						int minY = magnifierFreehandDraftPoints[0].y();
						int maxY = minY;
						for (const QPoint &pt : magnifierFreehandDraftPoints) {
							minX = (std::min)(minX, pt.x());
							maxX = (std::max)(maxX, pt.x());
							minY = (std::min)(minY, pt.y());
							maxY = (std::max)(maxY, pt.y());
						}
						const MagnifierRect bbox{minX, minY, maxX, maxY};
						if (bbox.isValidSelection()) {
							magnifierFreehandNormPoints.clear();
							magnifierFreehandNormPoints.reserve(
								magnifierFreehandDraftPoints.size());
							for (const QPoint &pt : magnifierFreehandDraftPoints) {
								magnifierFreehandNormPoints.emplace_back(
									double(pt.x() - bbox.left) /
										double(bbox.width()),
									double(pt.y() - bbox.top) /
										double(bbox.height()));
							}
							RebuildFreehandMaskTexture();
							magnifierRegion = QRect(bbox.left, bbox.top, bbox.width(),
										bbox.height());
							magnifierCanvasWidth = canvasW;
							magnifierCanvasHeight = canvasH;
							hasMagnifierRegion = true;
							if (magnifierExecuteAction)
								magnifierExecuteAction->setEnabled(true);
							UpdateMagnifierOutput();
						}
					}
				} else {
					const MagnifierRect rect = BuildMagnifierDragRect(
						magnifierStart.x(), magnifierStart.y(), sourceX, sourceY, canvasW,
						canvasH, proportional);
					if (rect.isValidSelection()) {
						magnifierRegion =
							QRect(rect.left, rect.top, rect.width(), rect.height());
						magnifierCanvasWidth = canvasW;
						magnifierCanvasHeight = canvasH;
						hasMagnifierRegion = true;
						if (magnifierExecuteAction)
							magnifierExecuteAction->setEnabled(true);
						UpdateMagnifierOutput();
					}
				}
			} else if (magnifierDragMode == MAGNIFIER_DRAG_MOVE) {
				const MagnifierRect init{
					magnifierDragInitialRect.left(), magnifierDragInitialRect.top(),
					magnifierDragInitialRect.left() + magnifierDragInitialRect.width(),
					magnifierDragInitialRect.top() + magnifierDragInitialRect.height()};
				const MagnifierRect moved = MoveMagnifierRect(
					init, sourceX - magnifierStart.x(), sourceY - magnifierStart.y(), canvasW,
					canvasH);
				magnifierRegion = QRect(moved.left, moved.top, moved.width(), moved.height());
				magnifierCanvasWidth = canvasW;
				magnifierCanvasHeight = canvasH;
				UpdateMagnifierOutput();
			} else if (magnifierDragMode >= MAGNIFIER_DRAG_RESIZE_TL) {
				const MagnifierRect init{
					magnifierDragInitialRect.left(), magnifierDragInitialRect.top(),
					magnifierDragInitialRect.left() + magnifierDragInitialRect.width(),
					magnifierDragInitialRect.top() + magnifierDragInitialRect.height()};
				const MagnifierRect resized = ResizeMagnifierRect(
					init, static_cast<MagnifierDragMode>(magnifierDragMode), sourceX, sourceY,
					canvasW, canvasH, proportional);
				magnifierRegion = QRect(resized.left, resized.top, resized.width(), resized.height());
				magnifierCanvasWidth = canvasW;
				magnifierCanvasHeight = canvasH;
				UpdateMagnifierOutput();
			}
		}
		magnifierDragging = false;
		magnifierDragMode = MAGNIFIER_DRAG_NONE;
		magnifierDraftRegion = QRect();
		magnifierFreehandDraftPoints.clear();
		int hoverX = 0;
		int hoverY = 0;
		const bool hoverIn = GetMagnifierRelativeXY(event->pos().x(), event->pos().y(), hoverX, hoverY, false);
		UpdateMagnifierHoverCursor(hoverX, hoverY, hoverIn);
		preview->update();
		return true;
	}
	if (tabletActive) {
		if (mouseUp) {
			tabletActive = false;
		} else {
			return true;
		}
	}
	if (event->button() == Qt::LeftButton && event->modifiers().testFlag(Qt::ControlModifier)) {
		if (!mouseUp) {
			scrollingFromX = event->pos().x();
			scrollingFromY = event->pos().y();
		}
		return true;
	}
	uint32_t clickCount = 1;
	if (event_type == QEvent::MouseButtonDblClick) {
		clickCount = 2;
	}

	struct obs_mouse_event mouseEvent = {};

	mouseEvent.modifiers = TranslateQtMouseEventModifiers(event);

	int32_t button = 0;

	switch (event->button()) {
	case Qt::LeftButton:
		button = MOUSE_LEFT;
		break;
	case Qt::MiddleButton:
		button = MOUSE_MIDDLE;
		break;
	case Qt::RightButton:
		button = MOUSE_RIGHT;
		break;
	default:
		blog(LOG_WARNING, "unknown button type %d", event->button());
		return false;
	}

	const bool insideSource = GetSourceRelativeXY(event->pos().x(), event->pos().y(), mouseEvent.x, mouseEvent.y);
	if (!mouseUp && !insideSource) {
		return false;
	}

	click_event ce{mouseEvent.x, mouseEvent.y, mouseEvent.modifiers, button, mouseUp, clickCount, nullptr};

	obs_source_t *scene_source = obs_frontend_get_current_scene();
	if (scene_source) {
		if (obs_scene_t *scene = obs_scene_from_source(scene_source)) {
			obs_scene_enum_items(scene, HandleSceneMouseClickEvent, &ce);
		}
		obs_source_release(scene_source);
	}
	if (ce.mouseTarget) {
		obs_source_send_mouse_click(ce.mouseTarget, &ce.mouseEvent, button, mouseUp, clickCount);
		if (mouseUp) {
			if (mouse_down_target) {
				if (mouse_down_target == draw_source) {
					obs_source_send_mouse_click(draw_source, &mouseEvent, button, mouseUp, clickCount);
				} else if (mouse_down_target != ce.mouseTarget) {
					obs_source_send_mouse_click(mouse_down_target, &mouseEvent, button, mouseUp, clickCount);
				}
				mouse_down_target = nullptr;
			}
		} else {
			mouse_down_target = ce.mouseTarget;
		}
	} else if (draw_source) {
		obs_source_send_mouse_click(draw_source, &mouseEvent, button, mouseUp, clickCount);
		if (mouseUp) {
			if (mouse_down_target && mouse_down_target != draw_source) {
				obs_source_send_mouse_click(mouse_down_target, &mouseEvent, button, mouseUp, clickCount);
			}
			mouse_down_target = nullptr;
		} else {
			mouse_down_target = draw_source;
		}
	} else if (mouseUp && mouse_down_target) {
		obs_source_send_mouse_click(mouse_down_target, &mouseEvent, button, mouseUp, clickCount);
		mouse_down_target = nullptr;
	} else {
		mouse_down_target = nullptr;
	}

	return true;
}

struct move_event {
	int32_t x;
	int32_t y;
	uint32_t modifiers;
	bool mouseLeave;
	obs_source_t *mouseTarget;
	obs_mouse_event mouseEvent;
};

static bool HandleSceneMouseMoveEvent(obs_scene_t *scene, obs_sceneitem_t *item, void *data)
{
	UNUSED_PARAMETER(scene);
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!source || (strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0 && !obs_source_is_group(source) &&
			!obs_source_is_scene(source))) {
		return true;
	}

	auto move_event = static_cast<struct move_event *>(data);

	matrix4 transform{};
	matrix4 invTransform{};
	vec3 transformedPos{};
	vec3 pos3{};
	vec3 pos3_{};

	vec3_set(&pos3, move_event->x, move_event->y, 0.0f);

	obs_sceneitem_get_box_transform(item, &transform);

	matrix4_inv(&invTransform, &transform);
	vec3_transform(&transformedPos, &pos3, &invTransform);
	vec3_transform(&pos3_, &transformedPos, &transform);

	if (CloseFloat(pos3.x, pos3_.x) && CloseFloat(pos3.y, pos3_.y) && transformedPos.x >= 0.0f && transformedPos.x <= 1.0f &&
	    transformedPos.y >= 0.0f && transformedPos.y <= 1.0f) {

		if (obs_source_is_group(source) || obs_source_is_scene(source)) {
			obs_scene_t *ss = obs_scene_from_source(source);
			if (!ss) {
				ss = obs_group_from_source(source);
			}

			struct move_event ce{(int32_t)(transformedPos.x * obs_source_get_base_width(source)),
					     (int32_t)(transformedPos.y * obs_source_get_base_height(source)),
					     move_event->modifiers, move_event->mouseLeave, nullptr};
			obs_scene_enum_items(ss, HandleSceneMouseMoveEvent, &ce);
			if (ce.mouseTarget) {
				move_event->mouseEvent.x = ce.mouseEvent.x;
				move_event->mouseEvent.y = ce.mouseEvent.y;
				move_event->mouseEvent.modifiers = ce.modifiers;
				move_event->mouseTarget = ce.mouseTarget;
				return false;
			}
		} else {
			move_event->mouseEvent.x = transformedPos.x * obs_source_get_base_width(source);
			move_event->mouseEvent.y = transformedPos.y * obs_source_get_base_height(source);
			move_event->mouseEvent.modifiers = move_event->modifiers;
			move_event->mouseTarget = source;
			return false;
		}
	}

	obs_mouse_event mouseEvent;
	mouseEvent.x = transformedPos.x * obs_source_get_base_width(source);
	mouseEvent.y = transformedPos.y * obs_source_get_base_height(source);
	mouseEvent.modifiers = move_event->modifiers;
	obs_source_send_mouse_move(source, &mouseEvent, true);

	return true;
}

bool DrawDock::HandleMouseMoveEvent(QMouseEvent *event)
{
	if (!event) {
		return false;
	}
	if (tabletActive) {
		return false;
	}
	const QEvent::Type eventType = event->type();
	const bool isMouseMove = eventType == QEvent::MouseMove;
	const bool isLeave = eventType == QEvent::Leave;
	const QPoint localPos =
		isMouseMove ? event->pos() : (preview ? preview->mapFromGlobal(QCursor::pos()) : QPoint());

	if (magnifierSelecting) {
		const int shape = magnifierShapeCombo ? ClampMagnifierShape(magnifierShapeCombo->currentData().toInt())
						      : MAGNIFIER_SHAPE_RECTANGLE;
		if (shape == MAGNIFIER_SHAPE_FULLSCREEN) {
			magnifierDragging = false;
			magnifierDragMode = MAGNIFIER_DRAG_NONE;
			if (preview)
				preview->unsetCursor();
			return true;
		}
		if (isMouseMove && magnifierDragging && (event->buttons() & Qt::LeftButton)) {
			int sourceX = 0;
			int sourceY = 0;
			if (GetMagnifierRelativeXY(localPos.x(), localPos.y(), sourceX, sourceY, true)) {
				uint32_t canvasW = 1;
				uint32_t canvasH = 1;
				GetCanvasDimensions(canvasW, canvasH);
				const bool proportional =
					event->modifiers().testFlag(Qt::ShiftModifier) || ShapeForcesProportional(shape);
				if (magnifierDragMode == MAGNIFIER_DRAG_CREATE) {
					if (shape == MAGNIFIER_SHAPE_FREEHAND) {
						if (magnifierFreehandDraftPoints.empty() ||
						    (magnifierFreehandDraftPoints.back() - QPoint(sourceX, sourceY))
								    .manhattanLength() >= 3) {
							magnifierFreehandDraftPoints.push_back(
								QPoint(sourceX, sourceY));
						}
					} else {
						const MagnifierRect rect = BuildMagnifierDragRect(
							magnifierStart.x(), magnifierStart.y(), sourceX, sourceY,
							canvasW, canvasH, proportional);
						magnifierDraftRegion =
							QRect(rect.left, rect.top, rect.width(), rect.height());
					}
				} else if (magnifierDragMode == MAGNIFIER_DRAG_MOVE) {
					const MagnifierRect init{
						magnifierDragInitialRect.left(), magnifierDragInitialRect.top(),
						magnifierDragInitialRect.left() + magnifierDragInitialRect.width(),
						magnifierDragInitialRect.top() + magnifierDragInitialRect.height()};
					const MagnifierRect moved = MoveMagnifierRect(
						init, sourceX - magnifierStart.x(), sourceY - magnifierStart.y(),
						canvasW, canvasH);
					magnifierRegion = QRect(moved.left, moved.top, moved.width(), moved.height());
					magnifierCanvasWidth = canvasW;
					magnifierCanvasHeight = canvasH;
					UpdateMagnifierOutput();
				} else if (magnifierDragMode >= MAGNIFIER_DRAG_RESIZE_TL) {
					const MagnifierRect init{
						magnifierDragInitialRect.left(), magnifierDragInitialRect.top(),
						magnifierDragInitialRect.left() + magnifierDragInitialRect.width(),
						magnifierDragInitialRect.top() + magnifierDragInitialRect.height()};
					const MagnifierRect resized = ResizeMagnifierRect(
						init, static_cast<MagnifierDragMode>(magnifierDragMode), sourceX,
						sourceY, canvasW, canvasH, proportional);
					magnifierRegion =
						QRect(resized.left, resized.top, resized.width(), resized.height());
					magnifierCanvasWidth = canvasW;
					magnifierCanvasHeight = canvasH;
					UpdateMagnifierOutput();
				}
				preview->update();
			}
			return true;
		}
		if (isMouseMove && event->buttons() == Qt::LeftButton &&
		    event->modifiers().testFlag(Qt::ControlModifier)) {
			QSize size = preview->size() * preview->devicePixelRatioF();
			if (size.width() > 0 && size.height() > 0) {
				scrollX = std::clamp(scrollX - float(localPos.x() - scrollingFromX) / size.width(),
						     0.0f, 1.0f);
				scrollY = std::clamp(scrollY - float(localPos.y() - scrollingFromY) / size.height(),
						     0.0f, 1.0f);
			}
			scrollingFromX = localPos.x();
			scrollingFromY = localPos.y();
			return true;
		}
		if (isLeave) {
			preview->setCursor(Qt::CrossCursor);
		} else {
			int hoverX = 0;
			int hoverY = 0;
			const bool hoverIn =
				GetMagnifierRelativeXY(localPos.x(), localPos.y(), hoverX, hoverY, false);
			UpdateMagnifierHoverCursor(hoverX, hoverY, hoverIn);
		}
		if (draw_source) {
			struct obs_mouse_event leaveEvent = {};
			obs_source_send_mouse_move(draw_source, &leaveEvent, true);
		}
		return true;
	}
	if (isMouseMove && event->buttons() == Qt::LeftButton && event->modifiers().testFlag(Qt::ControlModifier)) {

		QSize size = preview->size() * preview->devicePixelRatioF();
		scrollX -= float(localPos.x() - scrollingFromX) / size.width();
		scrollY -= float(localPos.y() - scrollingFromY) / size.height();
		if (scrollX < 0.0f) {
			scrollX = 0.0;
		}
		if (scrollX > 1.0f) {
			scrollX = 1.0f;
		}
		if (scrollY < 0.0f) {
			scrollY = 0.0;
		}
		if (scrollY > 1.0f) {
			scrollY = 1.0f;
		}
		scrollingFromX = localPos.x();
		scrollingFromY = localPos.y();
	}

	struct obs_mouse_event mouseEvent = {};

	bool mouseLeave = isLeave;

	if (!mouseLeave) {
		mouseEvent.modifiers = isMouseMove ? TranslateQtMouseEventModifiers(event) : 0;
		mouseLeave = !GetSourceRelativeXY(localPos.x(), localPos.y(), mouseEvent.x, mouseEvent.y);
	}

	move_event ce{mouseEvent.x, mouseEvent.y, mouseEvent.modifiers, mouseLeave, nullptr};

	if (!mouseLeave) {
		obs_source_t *scene_source = obs_frontend_get_current_scene();
		if (scene_source) {
			if (obs_scene_t *scene = obs_scene_from_source(scene_source)) {
				obs_scene_enum_items(scene, HandleSceneMouseMoveEvent, &ce);
			}
			obs_source_release(scene_source);
		}
		if (ce.mouseTarget) {
			obs_source_send_mouse_move(ce.mouseTarget, &ce.mouseEvent, false);
		}
	}

	if (draw_source) {
		obs_source_send_mouse_move(draw_source, &mouseEvent,
					   mouseLeave || (ce.mouseTarget && mouse_down_target != draw_source));
	}

	return true;
}

bool DrawDock::HandleMouseWheelEvent(QWheelEvent *event)
{
	struct obs_mouse_event mouseEvent = {};

	mouseEvent.modifiers = TranslateQtKeyboardEventModifiers(event, true);

	int xDelta = 0;
	int yDelta = 0;

	const QPoint angleDelta = event->angleDelta();
	if (!event->pixelDelta().isNull()) {
		if (angleDelta.x()) {
			xDelta = event->pixelDelta().x();
		} else {
			yDelta = event->pixelDelta().y();
		}
	} else {
		if (angleDelta.x()) {
			xDelta = angleDelta.x();
		} else {
			yDelta = angleDelta.y();
		}
	}

#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
	const QPointF position = event->position();
	const int x = position.x();
	const int y = position.y();
#else
	const int x = event->pos().x();
	const int y = event->pos().y();
#endif

	const bool insideSource = GetSourceRelativeXY(x, y, mouseEvent.x, mouseEvent.y);
	if ((QGuiApplication::keyboardModifiers() & Qt::ControlModifier) && yDelta != 0) {
		const auto factor = 1.0f + (0.0008f * yDelta);

		zoom *= factor;
		if (zoom < 1.0f) {
			zoom = 1.0f;
		}
		if (zoom > 100.0f) {
			zoom = 100.0f;
		}

	} else if (insideSource && draw_source) {
		obs_source_send_mouse_wheel(draw_source, &mouseEvent, xDelta, yDelta);
	}

	return true;
}

bool DrawDock::HandleFocusEvent(QFocusEvent *event)
{
	bool focus = event->type() == QEvent::FocusIn;

	if (draw_source) {
		obs_source_send_focus(draw_source, focus);
	}

	return true;
}

bool DrawDock::HandleKeyEvent(QKeyEvent *event)
{
	struct obs_key_event keyEvent;

	QByteArray text = event->text().toUtf8();
	keyEvent.modifiers = TranslateQtKeyboardEventModifiers(event, false);
	keyEvent.text = text.data();
	keyEvent.native_modifiers = event->nativeModifiers();
	keyEvent.native_scancode = event->nativeScanCode();
	keyEvent.native_vkey = event->nativeVirtualKey();

	bool keyUp = event->type() == QEvent::KeyRelease;

	if (event->key() == Qt::Key_Shift) {
		if (!keyUp) {
			keyEvent.modifiers |= INTERACT_SHIFT_KEY;
		} else if ((keyEvent.modifiers & INTERACT_SHIFT_KEY) == INTERACT_SHIFT_KEY) {
			keyEvent.modifiers -= INTERACT_SHIFT_KEY;
		}
	}

	if (draw_source) {
		obs_source_send_key_click(draw_source, &keyEvent, keyUp);
	}

	return true;
}

bool DrawDock::HandleTabletEvent(QTabletEvent *event)
{
	if (!event) {
		return false;
	}
	if (magnifierSelecting) {
		tabletActive = false;
		return false;
	}

	auto pressure = event->pressure();

	auto event_type = event->type();
	if (event_type == QEvent::TabletPress) {
		tabletActive = true;
	} else if (event_type == QEvent::TabletRelease) {
		tabletActive = false;
	} else if (pressure <= 0.0 && tabletActive) {
		tabletActive = false;
	} else if (pressure > 0.0 && !tabletActive) {
		pressure = 0.0;
	}

	int posx;
	int posy;
	GetSourceRelativeXY(event->position().x(), event->position().y(), posx, posy);
	click_event ce{posx, posy, 0, 0, pressure <= 0.0, 1, nullptr};

	obs_source_t *scene_source = obs_frontend_get_current_scene();
	if (scene_source) {
		if (obs_scene_t *scene = obs_scene_from_source(scene_source)) {
			obs_scene_enum_items(scene, HandleSceneMouseClickEvent, &ce);
		}
		obs_source_release(scene_source);
	}
	if (ce.mouseTarget) {
		auto ph = obs_source_get_proc_handler(ce.mouseTarget);
		if (ph) {
			struct calldata cd;
			calldata_init(&cd);
			calldata_set_int(&cd, "posx", ce.mouseEvent.x);
			calldata_set_int(&cd, "posy", ce.mouseEvent.y);
			calldata_set_float(&cd, "pressure", pressure);
			proc_handler_call(ph, "tablet", &cd);
			calldata_free(&cd);
		}
		if (pressure <= 0.0) {
			if (mouse_down_target) {
				if (mouse_down_target == draw_source) {
					ph = obs_source_get_proc_handler(draw_source);
					if (ph) {
						struct calldata cd;
						calldata_init(&cd);
						calldata_set_int(&cd, "posx", posx);
						calldata_set_int(&cd, "posy", posy);
						calldata_set_float(&cd, "pressure", pressure);
						proc_handler_call(ph, "tablet", &cd);
						calldata_free(&cd);
					}
				} else if (mouse_down_target != ce.mouseTarget) {
					ph = obs_source_get_proc_handler(mouse_down_target);
					if (ph) {
						struct calldata cd;
						calldata_init(&cd);
						calldata_set_int(&cd, "posx", posx);
						calldata_set_int(&cd, "posy", posy);
						calldata_set_float(&cd, "pressure", pressure);
						proc_handler_call(ph, "tablet", &cd);
						calldata_free(&cd);
					}
				}
				mouse_down_target = nullptr;
			}
		} else {
			mouse_down_target = ce.mouseTarget;
		}

	} else if (draw_source) {
		auto ph = obs_source_get_proc_handler(draw_source);
		if (ph) {
			struct calldata cd;
			calldata_init(&cd);
			calldata_set_int(&cd, "posx", posx);
			calldata_set_int(&cd, "posy", posy);
			calldata_set_float(&cd, "pressure", pressure);
			proc_handler_call(ph, "tablet", &cd);
			calldata_free(&cd);
		}
		if (pressure <= 0.0) {
			if (mouse_down_target && mouse_down_target != draw_source) {
				ph = obs_source_get_proc_handler(mouse_down_target);
				if (ph) {
					struct calldata cd;
					calldata_init(&cd);
					calldata_set_int(&cd, "posx", posx);
					calldata_set_int(&cd, "posy", posy);
					calldata_set_float(&cd, "pressure", pressure);
					proc_handler_call(ph, "tablet", &cd);
					calldata_free(&cd);
				}
			}
			mouse_down_target = nullptr;
		} else {
			mouse_down_target = draw_source;
		}
	} else if (pressure <= 0.0 && mouse_down_target) {
		auto ph = obs_source_get_proc_handler(mouse_down_target);
		if (ph) {
			struct calldata cd;
			calldata_init(&cd);
			calldata_set_int(&cd, "posx", posx);
			calldata_set_int(&cd, "posy", posy);
			calldata_set_float(&cd, "pressure", pressure);
			proc_handler_call(ph, "tablet", &cd);
			calldata_free(&cd);
		}
		mouse_down_target = nullptr;
	} else {
		mouse_down_target = nullptr;
	}

	return true;
}

OBSEventFilter *DrawDock::BuildEventFilter()
{
	return new OBSEventFilter([this](QObject *obj, QEvent *event) {
		UNUSED_PARAMETER(obj);

		switch (event->type()) {
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonRelease:
		case QEvent::MouseButtonDblClick:
			return this->HandleMouseClickEvent(static_cast<QMouseEvent *>(event));
		case QEvent::MouseMove:
		case QEvent::Enter:
		case QEvent::Leave:
			return this->HandleMouseMoveEvent(static_cast<QMouseEvent *>(event));

		case QEvent::Wheel:
			return this->HandleMouseWheelEvent(static_cast<QWheelEvent *>(event));
		case QEvent::FocusIn:
		case QEvent::FocusOut:
			return this->HandleFocusEvent(static_cast<QFocusEvent *>(event));
		case QEvent::KeyPress:
		case QEvent::KeyRelease:
			return this->HandleKeyEvent(static_cast<QKeyEvent *>(event));
		case QEvent::TabletPress:
		case QEvent::TabletRelease:
		case QEvent::TabletMove:
		case QEvent::TabletEnterProximity:
		case QEvent::TabletLeaveProximity:
			return this->HandleTabletEvent(static_cast<QTabletEvent *>(event));
		default:
			return false;
		}
	});
}

void DrawDock::frontend_event(enum obs_frontend_event event, void *data)
{
	DrawDock *window = static_cast<DrawDock *>(data);
	if (event == OBS_FRONTEND_EVENT_SCENE_CHANGED || event == OBS_FRONTEND_EVENT_TBAR_VALUE_CHANGED) {
		window->ResetMagnifierImmediateForTransition();
	} else if (event == OBS_FRONTEND_EVENT_TRANSITION_STOPPED) {
		if (window->preview)
			window->preview->update();
	} else if (event == OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED ||
		   event == OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED) {
		window->UpdateMagnifierToolbarVisibility();
		if (window->preview)
			window->preview->update();
	} else if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		window->FinishedLoad();
		window->CreateDrawSource();
	} else if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED) {
		window->CreateDrawSource();
	} else if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP || event == OBS_FRONTEND_EVENT_EXIT ||
		   event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN || event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING) {
		window->DestroyDrawSource();
	}
}

void DrawDock::CreateDrawSource(obs_source_t *new_source)
{
	static bool loading = false;
	if (loading) {
		return;
	}
	loading = true;
	bool set_output = true;
	for (uint32_t i = MAX_CHANNELS - 1; i > 0; i--) {
		obs_source_t *source = obs_get_output_source(i);
		if (!source) {
			continue;
		}
		if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
			obs_source_release(draw_source);
			if (draw_source != source) {
				draw_source = source;
			}
			set_output = false;
			break;
		}
		obs_source_release(source);
	}
	if (draw_source) {
		signal_handler_t *sh = obs_source_get_signal_handler(draw_source);
		signal_handler_disconnect(sh, "update", draw_source_update, this);
		signal_handler_disconnect(sh, "destroy", draw_source_destroy, this);
	} else if (new_source) {
		draw_source = obs_source_get_ref(new_source);
	} else {
		draw_source = obs_get_source_by_name("Global Draw Source");
	}

	if (draw_source && strcmp(obs_source_get_unversioned_id(draw_source), "draw_source") != 0) {
		obs_source_release(draw_source);
		draw_source = nullptr;
		loading = false;
		return;
	}

	obs_source_t *scene = obs_frontend_get_current_scene();
	obs_data_t *settings = config ? obs_data_get_obj(config, "global_draw_source") : nullptr;
	if (settings && obs_data_has_user_value(settings, "settings")) {
		if (!draw_source) {
			draw_source = obs_load_source(settings);
		}
		if (draw_source) {
			obs_data_release(settings);
			settings = obs_source_get_settings(draw_source);
		}
	}
	if (!settings) {
		settings = obs_data_create();
		obs_data_set_int(settings, "tool", 1);
		obs_data_set_double(settings, "tool_alpha", 50.0);
		if (!scene) {
			obs_data_set_int(settings, "width", 1920);
			obs_data_set_int(settings, "height", 1080);
		}
	}
	if (scene) {
		obs_data_set_int(settings, "width", obs_source_get_base_width(scene));
		obs_data_set_int(settings, "height", obs_source_get_base_height(scene));
		obs_source_release(scene);
	}
	if (!draw_source) {
		draw_source = obs_source_create("draw_source", "Global Draw Source", settings, nullptr);
	} else {
		obs_source_update(draw_source, settings);
	}
	obs_data_release(settings);

	loading = false;

	signal_handler_t *sh = obs_source_get_signal_handler(draw_source);
	signal_handler_connect(sh, "update", draw_source_update, this);
	signal_handler_connect(sh, "destroy", draw_source_destroy, this);
	if (set_output) {
		for (uint32_t i = MAX_CHANNELS - 1; i > 0; i--) {
			obs_source_t *source = obs_get_output_source(i);
			if (source) {
				if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
					obs_source_release(source);
					return;
				}
				obs_source_release(source);
				continue;
			}
			obs_set_output_source(i, draw_source);
			return;
		}
	}
}

static void ensure_directory(char *path)
{
#ifdef _WIN32
	char *backslash = strrchr(path, '\\');
	if (backslash) {
		*backslash = '/';
	}
#endif

	char *slash = strrchr(path, '/');
	if (slash) {
		*slash = 0;
		os_mkdirs(path);
		*slash = '/';
	}

#ifdef _WIN32
	if (backslash) {
		*backslash = '\\';
	}
#endif
}

void DrawDock::DestroyDrawSource()
{
	if (!draw_source) {
		return;
	}

	auto source = obs_source_get_ref(draw_source);
	if (!source) {
		draw_source = nullptr;
		return;
	}
	obs_source_release(draw_source);
	draw_source = nullptr;

	signal_handler_t *sh = obs_source_get_signal_handler(source);
	signal_handler_disconnect(sh, "update", draw_source_update, this);
	signal_handler_disconnect(sh, "destroy", draw_source_destroy, this);

	obs_data_t *gds = obs_save_source(source);
	if (gds) {
		obs_data_set_obj(config, "global_draw_source", gds);
		obs_data_release(gds);
	}
	SaveConfig();

	for (uint32_t i = 0; i < MAX_CHANNELS; i++) {
		obs_source_t *s = obs_get_output_source(i);
		if (!s) {
			continue;
		}
		if (s == source || strcmp(obs_source_get_name(s), "Global Draw Source") == 0) {
			obs_set_output_source(i, nullptr);
		}
		obs_source_release(s);
	}

	obs_source_release(source);
}

void DrawDock::UpdateMagnifierOutput()
{
	if (!magnifierAction || !magnifierAction->isChecked() || !magnifierExecuting)
		return;
	uint32_t width = 1;
	uint32_t height = 1;
	GetCanvasDimensions(width, height);
	magnifierCanvasWidth = width;
	magnifierCanvasHeight = height;

	const int shape = magnifierShapeCombo ? ClampMagnifierShape(magnifierShapeCombo->currentData().toInt())
					      : MAGNIFIER_SHAPE_RECTANGLE;
	const bool isFullscreenShape = (shape == MAGNIFIER_SHAPE_FULLSCREEN);
	const bool useCameraZoom = !hasMagnifierRegion || isFullscreenShape || magnifierCameraZoom.load();

	if (useCameraZoom) {
		float cx = 0.5f;
		float cy = 0.5f;
		if (hasMagnifierRegion && !isFullscreenShape) {
			const MagnifierRect rect{magnifierRegion.left(), magnifierRegion.top(),
						 magnifierRegion.left() + magnifierRegion.width(),
						 magnifierRegion.top() + magnifierRegion.height()};
			if (rect.isValidSelection()) {
				const MagnifierNormalizedRegion norm =
					ComputeMagnifierNormalizedRegion(rect, width, height);
				cx = norm.centerX;
				cy = norm.centerY;
			}
		}
		magnifierMinX.store(-0.02f);
		magnifierMinY.store(-0.02f);
		magnifierMaxX.store(1.02f);
		magnifierMaxY.store(1.02f);
		magnifierCenterX.store(cx);
		magnifierCenterY.store(cy);
		magnifierShapeType.store(MAGNIFIER_SHAPE_RECTANGLE);
		magnifierCameraZoomEffective.store(true);
		magnifierTargetZoom.store((float)magnificationSpin->value());
		magnifierZoomSpeed.store((float)zoomSpeedSpin->value());
		return;
	}

	const MagnifierRect rect{magnifierRegion.left(), magnifierRegion.top(),
				 magnifierRegion.left() + magnifierRegion.width(),
				 magnifierRegion.top() + magnifierRegion.height()};
	if (!rect.isValidSelection())
		return;

	const MagnifierNormalizedRegion norm = ComputeMagnifierNormalizedRegion(rect, width, height);

	magnifierMinX.store(norm.minX);
	magnifierMinY.store(norm.minY);
	magnifierMaxX.store(norm.maxX);
	magnifierMaxY.store(norm.maxY);
	magnifierCenterX.store(norm.centerX);
	magnifierCenterY.store(norm.centerY);
	magnifierShapeType.store(shape);
	magnifierCameraZoomEffective.store(false);
	magnifierTargetZoom.store((float)magnificationSpin->value());
	magnifierZoomSpeed.store((float)zoomSpeedSpin->value());
}

void DrawDock::SaveConfig()
{
	char *path = obs_module_config_path("config.json");
	if (!path) {
		return;
	}
	ensure_directory(path);

	obs_data_array_t *clearHotkeyData = obs_hotkey_save(clearHotkey);
	if (clearHotkeyData) {
		obs_data_set_array(config, "clear_hotkey", clearHotkeyData);
		obs_data_array_release(clearHotkeyData);
	}

	obs_data_array_t *showHotkeyData = nullptr;
	obs_data_array_t *hideHotkeyData = nullptr;
	obs_hotkey_pair_save(showHideHotkey, &showHotkeyData, &hideHotkeyData);
	if (showHotkeyData) {
		obs_data_set_array(config, "show_hotkey", showHotkeyData);
		obs_data_array_release(showHotkeyData);
	}
	if (hideHotkeyData) {
		obs_data_set_array(config, "hide_hotkey", hideHotkeyData);
		obs_data_array_release(hideHotkeyData);
	}

	if (magnifierToggleHotkey != OBS_INVALID_HOTKEY_ID) {
		if (obs_data_array_t *magToggleData = obs_hotkey_save(magnifierToggleHotkey)) {
			obs_data_set_array(config, "magnifier_toggle_hotkey", magToggleData);
			obs_data_array_release(magToggleData);
		}
	}
	if (magnifierShapeHotkey != OBS_INVALID_HOTKEY_ID) {
		if (obs_data_array_t *magShapeData = obs_hotkey_save(magnifierShapeHotkey)) {
			obs_data_set_array(config, "magnifier_shape_hotkey", magShapeData);
			obs_data_array_release(magShapeData);
		}
	}
	if (magnifierExecuteHotkey != OBS_INVALID_HOTKEY_ID) {
		if (obs_data_array_t *magExecData = obs_hotkey_save(magnifierExecuteHotkey)) {
			obs_data_set_array(config, "magnifier_execute_hotkey", magExecData);
			obs_data_array_release(magExecData);
		}
	}
	if (magnifierCameraZoomHotkey != OBS_INVALID_HOTKEY_ID) {
		if (obs_data_array_t *magCamData = obs_hotkey_save(magnifierCameraZoomHotkey)) {
			obs_data_set_array(config, "magnifier_camera_zoom_hotkey", magCamData);
			obs_data_array_release(magCamData);
		}
	}
	if (magnifierCameraZoomAction)
		obs_data_set_bool(config, "magnifier_camera_zoom", magnifierCameraZoomAction->isChecked());
	if (magnifierSpotlightAction)
		obs_data_set_bool(config, "magnifier_spotlight", magnifierSpotlightAction->isChecked());

	obs_data_array_t *tools = obs_data_get_array(config, "tools");
	size_t count = obs_data_array_count(tools);
	for (size_t i = 0; i < count; i++) {
		obs_data_t *ts = obs_data_array_item(tools, i);
		if (!ts) {
			continue;
		}

		for (auto j = favoriteToolHotkeys.begin(); j != favoriteToolHotkeys.end(); j++) {
			if (j->second.second == ts) {
				obs_data_array_t *hotkeys = obs_hotkey_save(j->first);
				obs_data_set_array(ts, "hotkeys", hotkeys);
				obs_data_array_release(hotkeys);
			}
		}
		obs_data_release(ts);
	}
	obs_data_array_release(tools);

	if (magnifierShapeCombo)
		obs_data_set_int(config, "magnifier_shape",
				 ClampMagnifierShape(magnifierShapeCombo->currentData().toInt()));
	if (magnificationSpin)
		obs_data_set_double(config, "magnifier_factor", magnificationSpin->value());
	if (zoomSpeedSpin)
		obs_data_set_double(config, "magnifier_zoom_speed", zoomSpeedSpin->value());

	if (obs_data_get_bool(config, "windowed")) {
		auto dock = (QDockWidget *)parent();
		obs_data_set_string(config, "window_geometry", dock->saveGeometry().toBase64().constData());
	}

	if (obs_data_save_json_safe(config, path, "tmp", "bak")) {
		blog(LOG_INFO, "[Draw Dock] Saved settings");
	} else {
		blog(LOG_ERROR, "[Draw Dock] Failed saving settings");
	}
	bfree(path);
}

void DrawDock::draw_source_update(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(cd);
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window) {
		return;
	}

	QMetaObject::invokeMethod(window, "DrawSourceUpdate", Qt::QueuedConnection);
}

void DrawDock::draw_source_destroy(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(cd);
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window) {
		return;
	}

	window->draw_source = nullptr;
}

void DrawDock::source_create(void *data, calldata_t *cd)
{
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window) {
		return;
	}

	obs_source_t *source = (obs_source_t *)calldata_ptr(cd, "source");
	if (!source) {
		return;
	}
	if (source == window->draw_source) {
		return;
	}
	if (strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0) {
		return;
	}
	if (strcmp(obs_source_get_name(source), "Global Draw Source") != 0) {
		return;
	}
	window->CreateDrawSource(source);
}

void DrawDock::source_transition_start(void *data, calldata_t *cd)
{
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window)
		return;
	obs_source_t *source = (obs_source_t *)calldata_ptr(cd, "source");
	if (!source)
		return;
	obs_source_t *mainTransition = obs_get_output_source(0);
	const bool isMainTransition = (mainTransition && source == mainTransition);
	if (mainTransition)
		obs_source_release(mainTransition);
	if (!isMainTransition)
		return;

	window->magnifierZoom.store(1.0f);
	window->magnifierTargetZoom.store(1.0f);
	QMetaObject::invokeMethod(
		window, [window]() { window->ResetMagnifierImmediateForTransition(); }, Qt::AutoConnection);
}

void DrawDock::magnifier_toggle_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (!pressed)
		return;
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window)
		return;
	QMetaObject::invokeMethod(
		window,
		[window]() {
			if (window->magnifierAction)
				window->magnifierAction->trigger();
		},
		Qt::AutoConnection);
}

void DrawDock::magnifier_shape_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (!pressed)
		return;
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window)
		return;
	QMetaObject::invokeMethod(
		window,
		[window]() {
			if (window->magnifierShapeCombo && window->magnifierShapeCombo->count() > 0) {
				const int next =
					(window->magnifierShapeCombo->currentIndex() + 1) % window->magnifierShapeCombo->count();
				window->magnifierShapeCombo->setCurrentIndex(next);
			}
		},
		Qt::AutoConnection);
}

void DrawDock::magnifier_execute_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (!pressed)
		return;
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window)
		return;
	QMetaObject::invokeMethod(
		window,
		[window]() {
			if (window->magnifierExecuteAction && window->magnifierExecuteAction->isEnabled())
				window->magnifierExecuteAction->trigger();
		},
		Qt::AutoConnection);
}

void DrawDock::magnifier_camera_zoom_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (!pressed)
		return;
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window)
		return;
	QMetaObject::invokeMethod(
		window,
		[window]() {
			if (window->magnifierCameraZoomAction)
				window->magnifierCameraZoomAction->trigger();
		},
		Qt::AutoConnection);
}

void DrawDock::video_reset(void *data, calldata_t *cd)
{
	UNUSED_PARAMETER(cd);
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window)
		return;

	struct obs_video_info ovi = {};
	if (!obs_get_video_info(&ovi) || ovi.base_width == 0 || ovi.base_height == 0)
		return;

	window->SyncMagnifierCanvasSize(ovi.base_width, ovi.base_height);

	if (!window->draw_source)
		return;

	if (obs_source_get_width(window->draw_source) == ovi.base_width &&
	    obs_source_get_height(window->draw_source) == ovi.base_height)
		return;

	obs_data_t *settings = obs_source_get_settings(window->draw_source);
	if (!settings)
		return;

	obs_data_set_int(settings, "width", ovi.base_width);
	obs_data_set_int(settings, "height", ovi.base_height);
	obs_source_update(window->draw_source, settings);
	obs_data_release(settings);
}

void DrawDock::DrawSourceUpdate()
{
	if (!draw_source) {
		return;
	}
	obs_data_t *settings = obs_source_get_settings(draw_source);
	if (!settings) {
		return;
	}

	int tool = (int)obs_data_get_int(settings, "tool");
	if (toolCombo->currentIndex() != tool) {
		toolCombo->setCurrentIndex(tool);
	}
	auto toolColor = obs_data_get_int(settings, "tool_color");
	QColor color = color_from_int(toolColor);
	auto w = toolbar->widgetForAction(colorAction);
	QString s("background: " + color.name() + ";");
	if (w->styleSheet() != s) {
		w->setStyleSheet(s);

		QPixmap pixmap(100, 100);
		pixmap.fill(color);
		QIcon colorIcon(pixmap);
		colorAction->setIcon(colorIcon);
	}

	auto size = obs_data_get_double(settings, "tool_size");
	if (abs(toolSizeSpin->value() - size) > 0.1) {
		toolSizeSpin->setValue(size);
	}

	auto alpha = obs_data_get_double(settings, "tool_alpha");
	auto erase = alpha < 0.0;
	if (eraseCheckbox->isChecked() != erase) {
		eraseCheckbox->setChecked(erase);
	}
	if (alpha >= 0.0 && abs(alphaSpin->value() - alpha) > 0.1) {
		alphaSpin->setValue(alpha);
	}

	if (tool == TOOL_STAMP || tool == TOOL_IMAGE) {
		imageAction->setIcon(CreateToolIcon(color, tool, alpha, size, obs_data_get_string(settings, "tool_image_file")));
	}

	obs_data_release(settings);
}

void DrawDock::DrawBackdrop(float cx, float cy)
{
	if (!box) {
		return;
	}

	GS_DEBUG_MARKER_BEGIN(GS_DEBUG_COLOR_DEFAULT, "DrawBackdrop");

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");

	vec4 colorVal;
	vec4_set(&colorVal, 0.0f, 0.0f, 0.0f, 1.0f);
	gs_effect_set_vec4(color, &colorVal);

	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);
	gs_matrix_push();
	gs_matrix_identity();
	gs_matrix_scale3f(float(cx), float(cy), 1.0f);

	gs_load_vertexbuffer(box);
	gs_draw(GS_TRISTRIP, 0, 0);

	gs_matrix_pop();
	gs_technique_end_pass(tech);
	gs_technique_end(tech);

	gs_load_vertexbuffer(nullptr);

	GS_DEBUG_MARKER_END();
}

void DrawDock::SceneChanged()
{
	obs_source_t *scene_source = obs_frontend_get_current_scene();
	if (!scene_source) {
		return;
	}
	obs_scene_t *scene = obs_scene_from_source(scene_source);
	obs_source_release(scene_source);
	if (!scene) {
		return;
	}

	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *data) {
			auto source = obs_sceneitem_get_source(item);
			if (!source || strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0) {
				return true;
			}
			DrawDock *window = static_cast<DrawDock *>(data);
			if (!window) {
				return true;
			}

			return true;
		},
		this);
}

QAction *DrawDock::AddFavoriteTool(obs_data_t *tool)
{
	auto toolName = obs_data_get_string(tool, "tool_name");
	obs_data_t *settings = obs_data_get_obj(tool, "settings");
	auto action = new QAction(CreateToolIcon(tool), QString::fromUtf8(toolName));
	connect(action, &QAction::triggered, [this, settings] { ApplyFavoriteTool(settings); });
	obs_data_release(settings);
	std::string hotKeyName = "DrawDockFavoriteTool.";
	hotKeyName += toolName;
	std::string hotKeyDescription = obs_module_text("DrawFavoriteTool");
	hotKeyDescription += " ";
	hotKeyDescription += toolName;
	auto hotkeyId = obs_hotkey_register_frontend(hotKeyName.c_str(), hotKeyDescription.c_str(), favorite_tool_hotkey, this);
	auto hotkeys = obs_data_get_array(tool, "hotkeys");
	if (hotkeys) {
		obs_hotkey_load(hotkeyId, hotkeys);
		obs_data_array_release(hotkeys);
	}
	favoriteToolHotkeys.emplace(hotkeyId, std::pair<QAction *, obs_data_t *>(action, tool));
	return action;
}

void DrawDock::clear_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(hotkey);
	UNUSED_PARAMETER(id);
	if (!pressed) {
		return;
	}

	DrawDock *window = static_cast<DrawDock *>(data);
	window->ClearDraw();
}

bool DrawDock::show_hotkey(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(hotkey);
	UNUSED_PARAMETER(id);
	if (!pressed) {
		return false;
	}
	DrawDock *window = static_cast<DrawDock *>(data);
	if (window->parentWidget()->isHidden()) {
		obs_queue_task(
			OBS_TASK_UI,
			[](void *param) {
				DrawDock *window = static_cast<DrawDock *>(param);
				window->parentWidget()->show();
			},
			data, false);
		return true;
	}
	return false;
}

bool DrawDock::hide_hotkey(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(hotkey);
	UNUSED_PARAMETER(id);
	if (!pressed) {
		return false;
	}
	DrawDock *window = static_cast<DrawDock *>(data);
	if (!window->parentWidget()->isHidden()) {
		obs_queue_task(
			OBS_TASK_UI,
			[](void *param) {
				DrawDock *window = static_cast<DrawDock *>(param);
				window->parentWidget()->hide();
			},
			data, false);
		return true;
	}
	return false;
}

void DrawDock::favorite_tool_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(hotkey);
	if (!pressed) {
		return;
	}

	DrawDock *window = static_cast<DrawDock *>(data);

	auto i = window->favoriteToolHotkeys.find(id);
	if (i == window->favoriteToolHotkeys.end()) {
		return;
	}

	obs_data_t *settings = obs_data_get_obj(i->second.second, "settings");
	window->ApplyFavoriteTool(settings);
	obs_data_release(settings);
}

void DrawDock::ApplyFavoriteTool(obs_data_t *settings)
{
	if (draw_source) {
		obs_source_update(draw_source, settings);
	}
	obs_source_t *scene_source = obs_frontend_get_current_scene();
	if (!scene_source) {
		return;
	}
	obs_scene_t *scene = obs_scene_from_source(scene_source);
	obs_source_release(scene_source);
	if (!scene) {
		return;
	}

	obs_scene_enum_items(scene, scene_apply_tool, settings);
}

QIcon DrawDock::CreateToolIcon(QColor toolColor, uint32_t tool, double alpha, double toolSize, const char *image)
{
	auto pixmap = QPixmap(256, 256);
	if (alpha >= 0.0) {
		pixmap.fill(QColor(0, 0, 0, 0));
		toolColor.setAlphaF(alpha / 100.0);
	} else {
		pixmap.fill(toolColor);
		toolColor = palette().button().color();
	}

	if (tool == TOOL_PENCIL) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, toolSize, Qt::SolidLine, Qt::RoundCap));
		QPainterPath path;
		path.moveTo(4 + toolSize / 2.0, 4 + toolSize / 2.0);
		path.cubicTo(64, 4 + toolSize / 2.0, 128, 64, 128, 128);
		path.cubicTo(128, 192, 252.0 - toolSize / 2.0, 192, 252.0 - toolSize / 2.0, 252.0 - toolSize / 2.0);
		painter.drawPath(path);
	} else if (tool == TOOL_BRUSH) {
		auto painter = QPainter(&pixmap);
		QPainterPath path;
		path.moveTo(4 + toolSize / 2.0, 4 + toolSize / 2.0);
		path.cubicTo(64, 4 + toolSize / 2.0, 128, 64, 128, 128);
		path.cubicTo(128, 192, 252.0 - toolSize / 2.0, 192, 252.0 - toolSize / 2.0, 252.0 - toolSize / 2.0);
		for (auto step = toolSize; step > 0.0; step -= 1.0) {
			auto c = toolColor;
			c.setAlphaF(toolColor.alphaF() / toolSize);
			painter.setPen(QPen(c, toolSize - step, Qt::SolidLine, Qt::RoundCap));
			painter.drawPath(path);
		}
	} else if (tool == TOOL_LINE) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, toolSize, Qt::SolidLine, Qt::RoundCap));
		painter.drawLine(128, toolSize / 2.0, 128, 256.0 - toolSize / 2.0);
	} else if (tool == TOOL_RECTANGLE_OUTLINE) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, toolSize));
		painter.drawRect(QRect(toolSize / 2.0, toolSize / 2.0, 256.0 - toolSize, 256.0 - toolSize));
	} else if (tool == TOOL_RECTANGLE_FILL) {
		auto painter = QPainter(&pixmap);
		painter.fillRect(QRect(4, 4, 248, 248), toolColor);
	} else if (tool == TOOL_ELLIPSE_OUTLINE) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, toolSize));
		painter.drawEllipse(QRect(toolSize / 2.0, toolSize / 2.0, 256.0 - toolSize, 256.0 - toolSize));
	} else if (tool == TOOL_ELLIPSE_FILL) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, 120));
		painter.drawEllipse(QRect(68, 68, 120, 120));
	} else if (tool == TOOL_SELECT_RECTANGLE) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, toolSize, Qt::DotLine));
		painter.drawRect(QRect(toolSize / 2.0, toolSize / 2.0, 256.0 - toolSize, 256.0 - toolSize));
	} else if (tool == TOOL_SELECT_ELLIPSE) {
		auto painter = QPainter(&pixmap);
		painter.setPen(QPen(toolColor, toolSize, Qt::DotLine));
		painter.drawEllipse(QRect(toolSize / 2.0, toolSize / 2.0, 256.0 - toolSize, 256.0 - toolSize));
	} else if (tool == TOOL_STAMP || tool == TOOL_IMAGE) {
		if (image && strlen(image)) {
			pixmap = QPixmap(QString::fromUtf8(image));
		}
	}

	return QIcon(pixmap);
}

QIcon DrawDock::CreateToolIcon(obs_data_t *ts)
{
	obs_data_t *settings = obs_data_get_obj(ts, "settings");
	auto toolColor = color_from_int(obs_data_get_int(settings, "tool_color"));
	auto tool = (uint32_t)obs_data_get_int(settings, "tool");
	auto alpha = obs_data_get_double(settings, "tool_alpha");
	auto toolSize = obs_data_get_double(settings, "tool_size") * 2.0;
	auto toolImage = obs_data_get_string(settings, "tool_image_file");
	obs_data_release(settings);
	return CreateToolIcon(toolColor, tool, alpha, toolSize, toolImage);
}

void DrawDock::PostLoad()
{
	vendor = obs_websocket_register_vendor("draw");
	if (!vendor) {
		return;
	}
	obs_websocket_vendor_register_request(vendor, "version", vendor_request_version, nullptr);
	obs_websocket_vendor_register_request(vendor, "clear", vendor_request_clear, nullptr);
	obs_websocket_vendor_register_request(vendor, "draw", vendor_request_draw, nullptr);
}

void DrawDock::FinishedLoad()
{
	UpdateMagnifierToolbarVisibility();
	auto imageIcon = static_cast<QMainWindow *>(obs_frontend_get_main_window())->property("imageIcon").value<QIcon>();
	imageAction->setIcon(imageIcon);
	toolCombo->setItemIcon(TOOL_STAMP, imageIcon);
	toolCombo->setItemIcon(TOOL_IMAGE, imageIcon);
	auto dock = (QDockWidget *)parent();
	if (obs_data_get_bool(config, "fullscreen")) {
		dock->setFloating(true);
		dock->setParent(nullptr);
		dock->setGeometry(QRect(obs_data_get_int(config, "fullscreen_left"), obs_data_get_int(config, "fullscreen_top"),
					obs_data_get_int(config, "fullscreen_width"),
					obs_data_get_int(config, "fullscreen_height")));
		dock->showFullScreen();
	} else if (obs_data_get_bool(config, "windowed")) {
		dock->setFloating(true);
		dock->setParent(nullptr);
		dock->showNormal();

		const char *geom = obs_data_get_string(config, "window_geometry");
		if (geom && strlen(geom)) {
			QByteArray ba = QByteArray::fromBase64(QByteArray(geom));
			dock->restoreGeometry(ba);
		}
	}
	if (obs_data_get_bool(config, "always_on_top")) {
		SetAlwaysOnTop(dock, true);
	}
}

void DrawDock::vendor_request_version(obs_data_t *request_data, obs_data_t *response_data, void *)
{
	UNUSED_PARAMETER(request_data);
	obs_data_set_string(response_data, "version", PROJECT_VERSION);
	obs_data_set_bool(response_data, "success", true);
}

void DrawDock::vendor_request_clear(obs_data_t *request_data, obs_data_t *response_data, void *)
{
	auto source_name = obs_data_get_string(request_data, "source");
	obs_source_t *source = nullptr;
	if (!source_name || !strlen(source_name)) {
		if (draw_dock && draw_dock->draw_source) {
			source = obs_source_get_ref(draw_dock->draw_source);
		}
	} else {
		source = obs_get_source_by_name(source_name);
	}
	if (!source) {
		obs_data_set_string(response_data, "error", "'source' not found");
		obs_data_set_bool(response_data, "success", false);
		return;
	}
	if (strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0) {
		obs_source_release(source);
		obs_data_set_string(response_data, "error", "'source' not a draw source");
		obs_data_set_bool(response_data, "success", false);
		return;
	}

	proc_handler_t *ph = obs_source_get_proc_handler(source);
	obs_source_release(source);
	if (!ph) {
		obs_data_set_bool(response_data, "success", false);
		return;
	}
	calldata_t d = {};
	obs_data_set_bool(response_data, "success", proc_handler_call(ph, "clear", &d));
}

void DrawDock::vendor_request_draw(obs_data_t *request_data, obs_data_t *response_data, void *)
{
	auto source_name = obs_data_get_string(request_data, "source");
	obs_source_t *source = nullptr;
	if (!source_name || !strlen(source_name)) {
		if (draw_dock && draw_dock->draw_source) {
			source = obs_source_get_ref(draw_dock->draw_source);
		}
	} else {
		source = obs_get_source_by_name(source_name);
	}
	if (!source) {
		obs_data_set_string(response_data, "error", "'source' not found");
		obs_data_set_bool(response_data, "success", false);
		return;
	}
	if (strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0) {
		obs_source_release(source);
		obs_data_set_string(response_data, "error", "'source' not a draw source");
		obs_data_set_bool(response_data, "success", false);
		return;
	}

	proc_handler_t *ph = obs_source_get_proc_handler(source);
	obs_source_release(source);
	if (!ph) {
		obs_data_set_bool(response_data, "success", false);
		return;
	}
	calldata_t d = {};
	calldata_init(&d);
	calldata_set_ptr(&d, "data", request_data);
	obs_data_set_bool(response_data, "success", proc_handler_call(ph, "draw", &d));
	calldata_free(&d);
}

void DrawDock::ClearDraw()
{
	if (draw_source) {
		proc_handler_t *ph = obs_source_get_proc_handler(draw_source);
		if (!ph) {
			return;
		}
		calldata_t d = {};
		proc_handler_call(ph, "clear", &d);
	}
	obs_source_t *scene_source = obs_frontend_get_current_scene();
	if (!scene_source) {
		return;
	}
	obs_scene_t *scene = obs_scene_from_source(scene_source);
	obs_source_release(scene_source);
	if (!scene) {
		return;
	}

	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *) {
			auto source = obs_sceneitem_get_source(item);
			if (!source || strcmp(obs_source_get_unversioned_id(source), "draw_source") != 0) {
				return true;
			}
			proc_handler_t *ph = obs_source_get_proc_handler(source);
			if (!ph) {
				return true;
			}
			calldata_t cd = {};
			proc_handler_call(ph, "clear", &cd);
			return true;
		},
		nullptr);
}

void DrawDock::OpenFullScreenProjector()
{
	int monitor = sender()->property("monitor").toInt();
	auto screen = QGuiApplication::screens()[monitor];
	auto dock = (QDockWidget *)parent();
	if (dock->parent()) {
		prevGeometry = dock->geometry();
		prevFloating = dock->isFloating();
		auto main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
		prevArea = main->dockWidgetArea(dock);
	}
	dock->setFloating(true);
	auto geometry = screen->geometry();
	dock->setGeometry(geometry);
	dock->setParent(nullptr);
	dock->showFullScreen();
	if (config) {
		obs_data_set_bool(config, "windowed", false);
		obs_data_set_bool(config, "fullscreen", true);
		obs_data_set_int(config, "fullscreen_left", geometry.left());
		obs_data_set_int(config, "fullscreen_top", geometry.top());
		obs_data_set_int(config, "fullscreen_width", geometry.width());
		obs_data_set_int(config, "fullscreen_height", geometry.height());
	}
}

void DrawDock::EscapeTriggered()
{
	auto dock = (QDockWidget *)parent();
	if (!dock->isFullScreen()) {
		return;
	}

	if (config) {
		obs_data_set_bool(config, "fullscreen", false);
	}
	auto main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	dock->setParent(main);
	dock->showNormal();
	if (!prevGeometry.isNull()) {
		if (dock->isFloating() != prevFloating) {
			dock->setFloating(prevFloating);
		}
		dock->setGeometry(prevGeometry);
		if (!prevFloating) {
			main->addDockWidget(prevArea, dock);
		}
	} else {
		if (!dock->isFloating()) {
			dock->setFloating(true);
		}
		dock->resize(860, 530);
	}
}

void DrawDock::showEvent(QShowEvent *)
{
	if (vendor) {
		obs_websocket_vendor_emit_event(vendor, "show", nullptr);
	}
}

void DrawDock::hideEvent(QHideEvent *)
{
	if (vendor) {
		obs_websocket_vendor_emit_event(vendor, "hide", nullptr);
	}
}

bool DrawDock::scene_undo(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_undo, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		proc_handler_t *ph = obs_source_get_proc_handler(source);
		if (!ph) {
			return true;
		}
		calldata_t cd = {};
		proc_handler_call(ph, "undo", &cd);
	}
	return true;
}

bool DrawDock::scene_redo(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_redo, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		proc_handler_t *ph = obs_source_get_proc_handler(source);
		if (!ph) {
			return true;
		}
		calldata_t cd = {};
		proc_handler_call(ph, "redo", &cd);
	}
	return true;
}

bool DrawDock::scene_tool(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_tool, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		int tool = *((int *)data);
		obs_data_t *ss = obs_source_get_settings(source);
		if (obs_data_get_int(ss, "tool") != tool) {
			obs_data_set_int(ss, "tool", tool);
			obs_source_update(source, ss);
		}
		obs_data_release(ss);
	}
	return true;
}

bool DrawDock::scene_tool_color(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_tool_color, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		long long longColor = *((long long *)data);
		obs_data_t *ss = obs_source_get_settings(source);
		if (obs_data_get_int(ss, "tool_color") != longColor) {
			obs_data_set_int(ss, "tool_color", longColor);
			obs_source_update(source, ss);
		}
		obs_data_release(ss);
	}
	return true;
}

bool DrawDock::scene_tool_image(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_tool_image, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		const char *path = (const char *)data;
		obs_data_t *ss = obs_source_get_settings(source);
		if (strcmp(obs_data_get_string(ss, "tool_image_file"), path) != 0) {
			obs_data_set_string(ss, "tool_image_file", path);
			obs_source_update(source, ss);
		}
		obs_data_release(ss);
	}
	return true;
}

bool DrawDock::scene_tool_size(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_tool_size, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		double size = *((double *)data);
		obs_data_t *ss = obs_source_get_settings(source);
		if (abs(obs_data_get_double(ss, "tool_size") - size) > 0.1) {
			obs_data_set_double(ss, "tool_size", size);
			obs_source_update(source, ss);
		}
		obs_data_release(ss);
	}
	return true;
}

bool DrawDock::scene_tool_alpha(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_tool_alpha, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		double alpha = *((double *)data);
		obs_data_t *ss = obs_source_get_settings(source);
		if (abs(obs_data_get_double(ss, "tool_alpha") - alpha) > 0.1) {
			obs_data_set_double(ss, "tool_alpha", alpha);
			obs_source_update(source, ss);
		}
		obs_data_release(ss);
	}
	return true;
}

bool DrawDock::scene_apply_tool(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (!obs_sceneitem_visible(item)) {
		return true;
	}
	auto source = obs_sceneitem_get_source(item);
	if (!source) {
		return true;
	}
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		scene = obs_group_from_source(source);
	}
	if (scene) {
		obs_scene_enum_items(scene, scene_apply_tool, data);
	} else if (strcmp(obs_source_get_unversioned_id(source), "draw_source") == 0) {
		obs_data_t *settings = (obs_data_t *)data;
		obs_source_update(source, settings);
	}
	return true;
}
