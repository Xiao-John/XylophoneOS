// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
#include "windowedge.h"
#include <QJsonObject>
#include <QPixmap>

class QMediaPlayer;
class QLabel;
class QListWidget;
class QLineEdit;
class QScrollArea;
class QPushButton;
class DesktopPreview;
class PageSlide;

/** Local prototype. Service-owned pages only consume explicitly supplied summaries. */
class SettingWindow final : public WindowEdge
{
    Q_OBJECT
public:
    SettingWindow(const QString &configPath, QWidget *desktop, const QString &profile = {});
    QJsonObject preferences() const { return m_saved; }
    QPixmap wallpaper(const QJsonObject &values) const;
    // Local file picker and future shell pickers share the same validation path.
    void chooseBackground(const QString &path, bool video);
    static QString clockFormat(const QJsonObject &values);
    // Providers supply display-safe, read-only values on the GUI thread.
    void supplyStatus(const QString &pageId, const QString &summary);
signals:
    void pageRequested(const QString &pageId);
    void previewChanged(const QJsonObject &values);
    void videoFrameReady(const QPixmap &frame);
    void preferencesSaved(const QJsonObject &values);
    void backgroundPickerRequested(bool video);
protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
private:
    void ensure_controls();
    void layoutShell();
    void moveSelection(bool animate);
    void applyBackground(const QJsonValue &source, const QPixmap &image);
    void updateBackgroundLabel(const QString &error = {});
    void stopVideo(QMediaPlayer *&player);
    void openBackground(bool open);
    void showPage();
    void search(const QString &query);
    bool save(const QString &key, const QJsonValue &value);
    bool save_error(const QString &message, bool uncertain = false);
    QString m_root, m_path;
    QPixmap m_original, m_media;
    QMediaPlayer *m_player = nullptr, *m_pending = nullptr;
    bool m_backgroundPage = false;
    int m_parentScroll = 0;
    QString m_mediaError;
    QWidget *m_navigation, *m_selection;
    QVariantAnimation m_selectionMotion;
    QJsonObject m_defaults, m_saved;
    QHash<QString, QString> m_status;
    QLabel *m_icon, *m_title;
    QListWidget *m_sidebar;
    QLineEdit *m_search;
    QScrollArea *m_scroll = nullptr;
    PageSlide *m_slide = nullptr;
    QPushButton *m_user;
    DesktopPreview *m_preview = nullptr;
    qreal m_scale = 0;
    bool m_readOnly = false;
    bool m_legacy = false;
    QString m_warning;
};
