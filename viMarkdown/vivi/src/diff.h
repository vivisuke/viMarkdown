#pragma once

#include "TextEdit.h"
#include <QPixmap>
#include <QStringConverter>
#include <QVector>
#include <QWidget>
#include <functional>

inline constexpr int kDiffMiniMapWidth = 40;
inline constexpr char PROP_FILE_PATH[] = "filePath";
inline constexpr char PROP_BASE_TITLE[] = "baseTitle";
inline constexpr char PROP_ENCODING[] = "encoding";
inline constexpr char PROP_WITH_BOM[] = "withBOM";
inline constexpr char PROP_USE_CRLF[] = "useCRLF";
inline constexpr char PROP_DIFF_MODE[] = "diffMode";
inline constexpr char PROP_DIFF_PEER_PATH[] = "diffPeerPath";
inline constexpr char PROP_DIFF_PEER_LABEL[] = "diffPeerLabel";
inline constexpr char PROP_DIFF_PEER_ENCODING[] = "diffPeerEncoding";
inline constexpr char PROP_DIFF_PEER_WITH_BOM[] = "diffPeerWithBOM";
inline constexpr char PROP_DIFF_PEER_USE_CRLF[] = "diffPeerUseCRLF";
inline constexpr int kEncodingEucJp = 10001;

bool readTextFileWithMeta(const QString &filePath, QString &outText,
                          int &outEncoding, bool &outWithBOM,
                          bool &outUseCRLF, QString &outErrMsg,
                          bool *outDecodeError = nullptr);

void computeDiffLayout(
    const TextEdit *leftEdit,
    const TextEdit *rightEdit,
    QVector<DiffDisplayRow> &rows1,
    QVector<DiffLineInfo> &info1,
    QVector<DiffDisplayRow> &rows2,
    QVector<DiffLineInfo> &info2);

class DiffMiniMap : public QWidget
{
public:
    explicit DiffMiniMap(QWidget *parent = nullptr);

    void setScrollCallback(std::function<void(int)> cb) { m_onScrollRequested = std::move(cb); }
    void updateMap(const QVector<DiffDisplayRow> &rows1, const QVector<DiffDisplayRow> &rows2);
    void setViewportRange(int firstVisibleLine, int visibleLines);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void jumpToY(qreal y);
    void rebuildPixmap();

    QVector<DiffDisplayRow> m_rows1;
    QVector<DiffDisplayRow> m_rows2;
    QPixmap m_mapPixmap;
    int m_totalLines = 1;
    int m_firstVisibleLine = 0;
    int m_visibleLines = 10;
    bool m_mousePressed = false;
    std::function<void(int)> m_onScrollRequested;
};
