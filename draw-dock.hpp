#pragma once
#include "qt-display.hpp"
#include <obs-frontend-api.h>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPoint>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QToolBar>
#include <QToolButton>
#include <atomic>
#include <vector>

typedef std::function<bool(QObject *, QEvent *)> EventFilterFunc;

class OBSEventFilter : public QObject {
	Q_OBJECT
public:
	OBSEventFilter(EventFilterFunc filter_) : filter(filter_) {}

protected:
	bool eventFilter(QObject *obj, QEvent *event) { return filter(obj, event); }

public:
	EventFilterFunc filter;
};

class DrawDock : public QFrame {
	Q_OBJECT
private:
	OBSEventFilter *eventFilter;
	OBSQTDisplay *preview;
	obs_source_t *draw_source = nullptr;
	gs_vertbuffer_t *box = nullptr;

	obs_source_t *mouse_down_target = nullptr;

	QToolBar *toolbar;
	QWidget *magnifierToolbar = nullptr;
	QToolButton *magnifierButton = nullptr;
	QToolButton *magnifierExecuteButton = nullptr;
	QToolButton *magnifierCameraZoomButton = nullptr;
	QToolButton *magnifierSpotlightButton = nullptr;
	QComboBox *drawCombo;
	QComboBox *toolCombo;
	QAction *colorAction;
	QAction *imageAction;
	QAction *clearAction;
	QAction *magnifierAction;
	QAction *magnifierExecuteAction = nullptr;
	QAction *magnifierCameraZoomAction = nullptr;
	QAction *magnifierSpotlightAction = nullptr;
	QComboBox *magnifierShapeCombo;
	QDoubleSpinBox *magnificationSpin;
	QDoubleSpinBox *zoomSpeedSpin;
	QDoubleSpinBox *toolSizeSpin;
	QDoubleSpinBox *alphaSpin;
	QCheckBox *eraseCheckbox;

	obs_data_t *config;
	std::map<obs_hotkey_id, std::pair<QAction *, obs_data_t *>> favoriteToolHotkeys;
	obs_hotkey_id clearHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_pair_id showHideHotkey = OBS_INVALID_HOTKEY_PAIR_ID;
	obs_hotkey_id magnifierToggleHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id magnifierShapeHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id magnifierExecuteHotkey = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id magnifierCameraZoomHotkey = OBS_INVALID_HOTKEY_ID;

	float zoom = 1.0f;
	float scrollX = 0.5f;
	float scrollY = 0.5f;
	int scrollingFromX = 0;
	int scrollingFromY = 0;
	QPoint magnifierStart;
	QRect magnifierRegion;
	QRect magnifierDraftRegion;
	QRect magnifierDragInitialRect;
	int magnifierDragMode = 0;
	std::vector<QPoint> magnifierFreehandDraftPoints;
	std::vector<QPointF> magnifierFreehandNormPoints;
	uint32_t magnifierCanvasWidth = 0;
	uint32_t magnifierCanvasHeight = 0;
	bool magnifierSelecting = false;
	bool magnifierDragging = false;
	bool hasMagnifierRegion = false;
	bool magnifierExecuting = false;
	std::atomic<float> magnifierCenterX{0.5f};
	std::atomic<float> magnifierCenterY{0.5f};
	std::atomic<float> magnifierMinX{0.5f};
	std::atomic<float> magnifierMinY{0.5f};
	std::atomic<float> magnifierMaxX{0.5f};
	std::atomic<float> magnifierMaxY{0.5f};
	std::atomic<int> magnifierShapeType{0};
	std::atomic<bool> magnifierSpotlight{false};
	std::atomic<bool> magnifierCameraZoom{false};
	std::atomic<bool> magnifierCameraZoomEffective{false};
	std::atomic<float> magnifierZoom{1.0f};
	std::atomic<float> magnifierTargetZoom{1.0f};
	std::atomic<float> magnifierZoomSpeed{2.0f};
	gs_effect_t *magnifierEffect = nullptr;
	gs_eparam_t *magnifierImageParam = nullptr;
	gs_eparam_t *magnifierMaskParam = nullptr;
	gs_eparam_t *magnifierCenterParam = nullptr;
	gs_eparam_t *magnifierRegionMinParam = nullptr;
	gs_eparam_t *magnifierRegionMaxParam = nullptr;
	gs_eparam_t *magnifierCanvasSizeParam = nullptr;
	gs_eparam_t *magnifierFactorParam = nullptr;
	gs_eparam_t *magnifierShapeParam = nullptr;
	gs_eparam_t *magnifierSpotlightParam = nullptr;
	gs_eparam_t *magnifierCameraZoomParam = nullptr;
	gs_texture_t *magnifierSourceTexture = nullptr;
	gs_texture_t *magnifierMaskTexture = nullptr;
	gs_texture_t *magnifierBadgeTexture = nullptr;
	uint32_t magnifierBadgeWidth = 0;
	uint32_t magnifierBadgeHeight = 0;
	QString magnifierBadgeCachedText;
	bool magnifierUnzoomedValid = false;
	bool tabletActive = false;

	QRect prevGeometry;
	bool prevFloating;
	Qt::DockWidgetArea prevArea;

	void *vendor = nullptr;

	void GetCanvasDimensions(uint32_t &width, uint32_t &height) const;
	bool GetMagnifierRelativeXY(int mouseX, int mouseY, int &x, int &y, bool clampToBounds);
	int GetMagnifierHandleTolerance() const;
	void UpdateMagnifierHoverCursor(int sourceX, int sourceY, bool inBounds);
	void RebuildFreehandMaskTexture();
	void UpdateMagnifierBadgeTexture();
	void ResetMagnifierImmediateForTransition();
	void UpdateMagnifierToolbarVisibility();
	QIcon CreateMagnifierIcon(bool active = false) const;
	QIcon CreateMagnifierExecuteIcon(bool executing = false) const;
	QIcon CreateMagnifierCameraZoomIcon(bool active = false) const;
	QIcon CreateMagnifierSpotlightIcon(bool active = false) const;
	QIcon CreateMagnifierShapeIcon(int shape) const;
	void SyncMagnifierCanvasSize(uint32_t width, uint32_t height);
	bool GetSourceRelativeXY(int mouseX, int mouseY, int &x, int &y);

	bool HandleMouseClickEvent(QMouseEvent *event);
	bool HandleMouseMoveEvent(QMouseEvent *event);
	bool HandleMouseWheelEvent(QWheelEvent *event);
	bool HandleFocusEvent(QFocusEvent *event);
	bool HandleKeyEvent(QKeyEvent *event);
	bool HandleTabletEvent(QTabletEvent *event);
	OBSEventFilter *BuildEventFilter();

	void DrawBackdrop(float cx, float cy);

	void CreateDrawSource(obs_source_t *source = nullptr);
	void DestroyDrawSource();

	void SaveConfig();
	void UpdateMagnifierOutput();

	void ClearDraw();

	QAction *AddFavoriteTool(obs_data_t *settings = nullptr);
	void ApplyFavoriteTool(obs_data_t *settings = nullptr);
	QIcon CreateToolIcon(obs_data_t *settings);
	QIcon CreateToolIcon(QColor toolColor, uint32_t tool, double alpha = 100.0, double toolSize = 20.0,
			     const char *image = nullptr);

	static void DrawPreview(void *data, uint32_t cx, uint32_t cy);
	static void DrawMagnifierOutput(void *data);
	static void MagnifierTick(void *data, float seconds);
	static void frontend_event(enum obs_frontend_event event, void *data);
	static void draw_source_update(void *data, calldata_t *cd);
	static void draw_source_destroy(void *data, calldata_t *cd);
	static void source_create(void *data, calldata_t *cd);
	static void source_transition_start(void *data, calldata_t *cd);
	static void video_reset(void *data, calldata_t *cd);
	static void clear_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
	static bool show_hotkey(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed);
	static bool hide_hotkey(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed);
	static void magnifier_toggle_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
	static void magnifier_shape_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
	static void magnifier_execute_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
	static void magnifier_camera_zoom_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
	static void favorite_tool_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed);
	static void vendor_request_version(obs_data_t *request_data, obs_data_t *response_data, void *);
	static void vendor_request_clear(obs_data_t *request_data, obs_data_t *response_data, void *);
	static void vendor_request_draw(obs_data_t *request_data, obs_data_t *response_data, void *);

	static bool scene_undo(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_redo(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_tool(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_tool_color(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_tool_image(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_tool_size(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_tool_alpha(obs_scene_t *, obs_sceneitem_t *item, void *);
	static bool scene_apply_tool(obs_scene_t *, obs_sceneitem_t *item, void *);

protected:
	virtual void showEvent(QShowEvent *) override;
	virtual void hideEvent(QHideEvent *) override;

private slots:
	void DrawSourceUpdate();
	void SceneChanged();
	void OpenFullScreenProjector();
	void EscapeTriggered();

public:
	void PostLoad();
	void FinishedLoad();
	DrawDock(QWidget *parent = nullptr);
	~DrawDock();
};
