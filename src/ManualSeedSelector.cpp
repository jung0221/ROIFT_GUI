/**
 * ManualSeedSelector.cpp - TABBED UI VERSION
 *
 * Implementation of the manual seed selector window for ROIFT segmentation.
 * Uses Qt widgets for GUI and ITK for image I/O.
 *
 * All controls are inline in tabs (NO popup dialogs).
 */

#include "ManualSeedSelector.h"
#include "SectionGroup.h"
#include "SegmentationRunner.h"
#include "SeedFiles.h"
#include "ColorUtils.h"
#include "Mask3DView.h"
#include "MaskListDelegate.h"
#include "PlaneSegmentation.h"
#include "RangeSlider.h"

#include <QColorDialog>
#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QSizePolicy>
#include <QApplication>
#include <QGuiApplication>
#include <QClipboard>
#include <QCursor>
#include <QToolTip>
#include <QPushButton>
#include <QFileDialog>
#include <QLabel>
#include <QImage>
#include <QBuffer>
#include <QByteArray>
#include <QPixmap>
#include <QPainter>
#include <QFontMetrics>
#include <QInputDialog>
#include <QLineEdit>
#include <QLocale>
#include <QShortcut>
#include <QKeySequence>
#include <QMessageBox>
#include <QProgressDialog>
#include <QScrollArea>
#include <QTabWidget>
#include <QToolBar>
#include <QAction>
#include <QSettings>
#include <QSignalBlocker>
#include <QGroupBox>
#include <QCheckBox>
#include "CollapsibleSection.h"
#include <QComboBox>
#include <QRadioButton>
#include <QButtonGroup>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QSlider>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QFrame>
#include <QToolButton>
#include <QSplitter>
#include <QListWidget>
#include <QScrollBar>
#include <QMenu>
#include <QPlainTextEdit>
#include <QTreeWidget>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QEventLoop>
#include <QTimer>
#include <QTime>
#include <QResizeEvent>
#include <QMoveEvent>
#include <QWindow>

#include <array>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <unordered_map>
#include <cmath>
#include <limits>
#include <fstream>
#include <iostream>
#include <set>
#include <unordered_set>
#include <utility>
#include <filesystem>
#include <thread>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QVector>
#include <QUrl>
#if defined(ROIFT_HAS_QT_SVG)
#include <QSvgRenderer>
#endif

#include <itkImage.h>
#include <itkImageFileReader.h>
#include <itkImageRegionConstIterator.h>
#include <itkImageRegionIterator.h>
#include <itkImageFileWriter.h>
#include <itkNiftiImageIO.h>
#include <zlib.h>

#include "NpzImportDialog.h"
#include "Theme.h"
#include "UiUtils.h"

using namespace UiUtils;

namespace
{
// Item order of the Scope (Volume first), Plane, Mode and Method combos.
constexpr int kSliceScope = 1;
// One 60 Hz frame. Input that arrives faster than this (a pointer at 1 kHz dragging a
// slider) is drawn once per interval instead of once per event: on a 704 x 704 x 640
// volume each recomposition took 3 ms and a drag was starving the paint loop.
constexpr int kViewUpdateIntervalMs = 16;
constexpr int kAxialPlaneItem = 0;
constexpr int kSagittalPlaneItem = 1;
constexpr int kCoronalPlaneItem = 2;
constexpr int kMultiLabelMode = 0;
constexpr int kStandardMethod = 0;

QString planeName(planar::Plane plane)
{
    switch (plane)
    {
    case planar::Plane::Sagittal:
        return "sagittal";
    case planar::Plane::Coronal:
        return "coronal";
    case planar::Plane::Axial:
    default:
        return "axial";
    }
}
} // namespace

namespace
{
// Columns of the Labels table; the label value is stored on its own column as Qt::UserRole.
enum LabelColumn
{
    kLabelShowColumn = 0,
    kLabelLockColumn,
    kLabelValueColumn,
    kLabelNameColumn,
    kLabelVoxelsColumn,
    kLabelColumnCount
};
} // namespace

ManualSeedSelector::ManualSeedSelector(const std::string &niftiPath, QWidget *parent)
    : QMainWindow(parent)
{
    setupUi();
    if (!niftiPath.empty())
        addImagesFromPaths({QString::fromStdString(niftiPath)});
}

ManualSeedSelector::~ManualSeedSelector()
{
    qApp->removeEventFilter(this);
    waitForAutosave();
    stopSegmentationWorker(true);
    // A read cannot be interrupted; its result is dropped with the window's
    // event queue, but the thread has to be gone before the members it reads.
    if (m_imageLoadWorker.joinable())
        m_imageLoadWorker.join();
}

bool ManualSeedSelector::useLegacyBinaryMode() const
{
    return m_segmentationModeCombo && m_segmentationModeCombo->currentIndex() == 1;
}

void ManualSeedSelector::refreshSegmentationProgressDisplay()
{
    if (!m_segmentationProgressBar)
        return;

    const QString label = m_segmentationProgressLabel.trimmed().isEmpty()
                              ? "Segmentation running..."
                              : m_segmentationProgressLabel.trimmed();
    const int queuedCount = static_cast<int>(m_pendingSegmentationTasks.size());
    const QString queueSuffix =
        queuedCount > 0 ? QString(" | queue %1").arg(queuedCount) : QString();

    if (m_segmentationProgressTotal > 0)
    {
        const int clampedTotal = std::max(1, m_segmentationProgressTotal);
        const int clampedDone = std::clamp(m_segmentationProgressDone, 0, clampedTotal);
        m_segmentationProgressBar->setRange(0, clampedTotal);
        m_segmentationProgressBar->setValue(clampedDone);
        m_segmentationProgressBar->setFormat(QString("%1 %2/%3 (%p%)%4")
                                                 .arg(label)
                                                 .arg(clampedDone)
                                                 .arg(clampedTotal)
                                                 .arg(queueSuffix));
    }
    else
    {
        m_segmentationProgressBar->setRange(0, 0);
        m_segmentationProgressBar->setFormat(label + queueSuffix);
    }
    m_segmentationProgressBar->setVisible(m_segmentationWorkerActive.load());
}

void ManualSeedSelector::launchSegmentationTask(PendingSegmentationTask &&task)
{
    if (m_segmentationWorker.joinable())
        m_segmentationWorker.join();
    m_segmentationStopRequested.store(false);

    m_segmentationWorkerActive.store(true);

    if (!task.initialMessage.trimmed().isEmpty())
        appendSegmentationLog(task.initialMessage);
    for (const QString &line : task.initialLogs)
        appendSegmentationLog(line);
    if (m_statusLabel)
        m_statusLabel->setText("Segmentation started in background.");

    m_segmentationProgressLabel = task.progressLabel;
    m_segmentationProgressDone = 0;
    m_segmentationProgressTotal = task.progressTotal;
    refreshSegmentationProgressDisplay();

    m_segmentationWorker = std::thread([task = std::move(task.task)]() mutable
                                       { task(); });
}

bool ManualSeedSelector::startSegmentationTask(std::function<void()> task,
                                               const QString &initialMessage,
                                               const QStringList &initialLogs,
                                               const QString &progressLabel,
                                               int progressTotal)
{
    if (!task)
        return false;

    PendingSegmentationTask pendingTask{
        std::move(task),
        initialMessage,
        initialLogs,
        progressLabel,
        progressTotal};

    if (m_segmentationWorkerActive.load())
    {
        m_pendingSegmentationTasks.push_back(std::move(pendingTask));
        const int queueSize = static_cast<int>(m_pendingSegmentationTasks.size());
        appendSegmentationLog(QString("Queued segmentation task #%1.").arg(queueSize));
        if (m_statusLabel)
            m_statusLabel->setText(QString("Segmentation queued. Pending: %1").arg(queueSize));
        refreshSegmentationProgressDisplay();
        return true;
    }

    launchSegmentationTask(std::move(pendingTask));
    return true;
}

void ManualSeedSelector::appendSegmentationLog(const QString &message)
{
    if (!m_logConsole)
        return;

    const QString trimmed = message.trimmed();
    if (trimmed.isEmpty())
        return;

    const QString stamped = QString("[%1] %2")
                                .arg(QTime::currentTime().toString("HH:mm:ss"),
                                     trimmed);
    m_logConsole->appendPlainText(stamped);
    m_logConsole->ensureCursorVisible();
}

void ManualSeedSelector::setSegmentationTaskProgress(const QString &message, int done, int total)
{
    m_segmentationProgressLabel = message.trimmed().isEmpty() ? "Segmentation running..." : message.trimmed();
    m_segmentationProgressDone = done;
    m_segmentationProgressTotal = total;
    refreshSegmentationProgressDisplay();
}

int ManualSeedSelector::findImageIndexByPath(const QString &imagePath) const
{
    const QString normalizedTarget = QDir::cleanPath(QFileInfo(imagePath).absoluteFilePath());
    if (normalizedTarget.isEmpty())
        return -1;

    for (int i = 0; i < static_cast<int>(m_images.size()); ++i)
    {
        const QString candidate = QDir::cleanPath(
            QFileInfo(QString::fromStdString(m_images[static_cast<size_t>(i)].imagePath)).absoluteFilePath());
        if (candidate == normalizedTarget)
            return i;
    }
    return -1;
}

void ManualSeedSelector::completeSegmentationTask(bool success,
                                                  const QString &summary,
                                                  const QString &sourceImagePath,
                                                  const QStringList &generatedMaskPaths)
{
    m_segmentationWorkerActive.store(false);
    if (m_segmentationWorker.joinable())
        m_segmentationWorker.join();

    const int sourceImageIndex = findImageIndexByPath(sourceImagePath);
    bool refreshCurrentLists = false;
    std::unordered_set<std::string> seenMaskPaths;
    for (const QString &maskPath : generatedMaskPaths)
    {
        const QString normalizedMaskPath = QDir::cleanPath(QFileInfo(maskPath).absoluteFilePath());
        if (normalizedMaskPath.isEmpty() || !QFileInfo::exists(normalizedMaskPath))
            continue;

        const std::string key = normalizedMaskPath.toStdString();
        if (!seenMaskPaths.insert(key).second)
            continue;

        if (sourceImageIndex >= 0 && sourceImageIndex < static_cast<int>(m_images.size()))
        {
            auto &maskPaths = m_images[static_cast<size_t>(sourceImageIndex)].maskPaths;
            if (std::find(maskPaths.begin(), maskPaths.end(), key) == maskPaths.end())
                maskPaths.push_back(key);
            if (sourceImageIndex == m_currentImageIndex)
                refreshCurrentLists = true;
        }
        else
        {
            if (std::find(m_unassignedMaskPaths.begin(), m_unassignedMaskPaths.end(), key) == m_unassignedMaskPaths.end())
                m_unassignedMaskPaths.push_back(key);
            if (m_currentImageIndex < 0)
                refreshCurrentLists = true;
        }
    }

    if (sourceImageIndex >= 0 && sourceImageIndex < static_cast<int>(m_images.size()))
    {
        autoDetectAssociatedFilesForImage(sourceImageIndex, false);
        if (sourceImageIndex == m_currentImageIndex)
            refreshCurrentLists = true;
    }

    if (refreshCurrentLists)
        updateMaskSeedLists();

    if (!summary.trimmed().isEmpty())
    {
        appendSegmentationLog(summary);
        if (m_statusLabel)
            m_statusLabel->setText(summary);
    }
    else if (m_statusLabel)
    {
        m_statusLabel->setText(success ? "Background segmentation finished." : "Background segmentation failed.");
    }

    if (!m_pendingSegmentationTasks.empty())
    {
        PendingSegmentationTask nextTask = std::move(m_pendingSegmentationTasks.front());
        m_pendingSegmentationTasks.pop_front();
        appendSegmentationLog(
            QString("Starting queued segmentation. Remaining queue: %1")
                .arg(m_pendingSegmentationTasks.size()));
        launchSegmentationTask(std::move(nextTask));
        return;
    }

    m_segmentationProgressLabel.clear();
    m_segmentationProgressDone = -1;
    m_segmentationProgressTotal = -1;
    if (m_segmentationProgressBar)
    {
        m_segmentationProgressBar->setVisible(false);
        m_segmentationProgressBar->setRange(0, 100);
        m_segmentationProgressBar->setValue(0);
        m_segmentationProgressBar->setFormat("Segmentation");
    }
}

void ManualSeedSelector::stopSegmentationWorker(bool waitForJoin)
{
    m_segmentationStopRequested.store(true);
    if (waitForJoin && m_segmentationWorker.joinable())
        m_segmentationWorker.join();

    m_pendingSegmentationTasks.clear();
    m_segmentationWorkerActive.store(false);
    m_segmentationProgressLabel.clear();
    m_segmentationProgressDone = -1;
    m_segmentationProgressTotal = -1;
    if (m_segmentationProgressBar)
        m_segmentationProgressBar->setVisible(false);
}

void ManualSeedSelector::clampWindowToCurrentScreen()
{
    if (m_clampingWindowGeometry || isFullScreen() || isMaximized())
        return;

    QScreen *screen = QGuiApplication::screenAt(frameGeometry().center());
    if (!screen && windowHandle())
        screen = windowHandle()->screen();
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;

    const QRect avail = screen->availableGeometry();
    const QRect frame = frameGeometry();
    const QRect client = geometry();

    // Convert between frame/client geometries to preserve WM decorations.
    const int leftMargin = client.x() - frame.x();
    const int topMargin = client.y() - frame.y();
    const int rightMargin = frame.right() - client.right();
    const int bottomMargin = frame.bottom() - client.bottom();

    QRect clampedFrame = frame;
    if (clampedFrame.width() > avail.width())
        clampedFrame.setWidth(avail.width());
    if (clampedFrame.height() > avail.height())
        clampedFrame.setHeight(avail.height());
    if (clampedFrame.left() < avail.left())
        clampedFrame.moveLeft(avail.left());
    if (clampedFrame.top() < avail.top())
        clampedFrame.moveTop(avail.top());
    if (clampedFrame.right() > avail.right())
        clampedFrame.moveRight(avail.right());
    if (clampedFrame.bottom() > avail.bottom())
        clampedFrame.moveBottom(avail.bottom());

    if (clampedFrame == frame)
        return;

    QRect newClient(
        clampedFrame.x() + leftMargin,
        clampedFrame.y() + topMargin,
        std::max(1, clampedFrame.width() - leftMargin - rightMargin),
        std::max(1, clampedFrame.height() - topMargin - bottomMargin));

    m_clampingWindowGeometry = true;
    setGeometry(newClient);
    m_clampingWindowGeometry = false;
}

void ManualSeedSelector::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    clampWindowToCurrentScreen();
}

void ManualSeedSelector::moveEvent(QMoveEvent *event)
{
    QMainWindow::moveEvent(event);
    clampWindowToCurrentScreen();
}

bool ManualSeedSelector::applyMaskFromPath(const std::string &path)
{
    const bool ok = loadMaskFromFile(path);
    if (!ok)
        return false;

    // Nobody clicked an eye for this one — it arrived from a segmentation run
    // or the command line — so open it here rather than land the result on a
    // viewer that shows nothing.
    setActiveMaskVisible();

    if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
    {
        const std::string absolutePath =
            QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath()).toStdString();
        auto &maskPaths = m_images[m_currentImageIndex].maskPaths;
        if (std::find(maskPaths.begin(), maskPaths.end(), absolutePath) == maskPaths.end())
            maskPaths.push_back(absolutePath);
    }
    else
    {
        const std::string absolutePath =
            QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath()).toStdString();
        if (std::find(m_unassignedMaskPaths.begin(), m_unassignedMaskPaths.end(), absolutePath) == m_unassignedMaskPaths.end())
            m_unassignedMaskPaths.push_back(absolutePath);
    }

    refreshAssociatedFilesForCurrentImage();
    updateViews();
    return true;
}

bool ManualSeedSelector::applySeedsFromPath(const std::string &path)
{
    if (!loadSeedsFromFile(path))
        return false;

    if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
    {
        const std::string absolutePath =
            QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath()).toStdString();
        auto &seedPaths = m_images[m_currentImageIndex].seedPaths;
        if (std::find(seedPaths.begin(), seedPaths.end(), absolutePath) == seedPaths.end())
            seedPaths.push_back(absolutePath);
        updateMaskSeedLists();
    }
    return true;
}

bool ManualSeedSelector::attachFilesToImage(const QString &imagePath, const QStringList &maskPaths, const QString &seedsPath)
{
    const int index = findImageIndexByPath(imagePath);
    if (index < 0)
        return false;

    ImageData &data = m_images[static_cast<size_t>(index)];
    for (const QString &maskPath : maskPaths)
        data.masksToOpen.push_back(maskPath.toStdString());
    if (!seedsPath.isEmpty())
        data.seedsToOpen = seedsPath.toStdString();
    if (index == m_currentImageIndex && hasImage())
        openAttachedFiles();
    return true;
}

void ManualSeedSelector::openAttachedFiles()
{
    if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size()))
        return;

    // Taken out first, so a file that fails is not retried at the next visit.
    ImageData &data = m_images[static_cast<size_t>(m_currentImageIndex)];
    const std::vector<std::string> masks = std::exchange(data.masksToOpen, {});
    const std::string seeds = std::exchange(data.seedsToOpen, {});
    for (const std::string &mask : masks)
    {
        if (!applyMaskFromPath(mask))
            std::cerr << "Warning: failed to load mask from " << mask << "\n";
    }
    if (!seeds.empty() && !applySeedsFromPath(seeds))
        std::cerr << "Warning: failed to load seeds from " << seeds << "\n";
}

void ManualSeedSelector::refreshAssociatedFilesForCurrentImage(bool forceDetect)
{
    if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size()))
    {
        updateMaskSeedLists();
        return;
    }

    autoDetectAssociatedFilesForImage(m_currentImageIndex, forceDetect);
    updateMaskSeedLists();
}

int ManualSeedSelector::addImagesFromPaths(const QStringList &paths)
{
    int duplicateCount = 0;
    int missingCount = 0;
    const int added = addImagesToList(paths, &duplicateCount, &missingCount);

    if (m_statusLabel)
    {
        QString status = QString("Added %1 image(s)").arg(added);
        if (duplicateCount > 0)
            status += QString(", %1 duplicate(s) skipped").arg(duplicateCount);
        if (missingCount > 0)
            status += QString(", %1 missing path(s) skipped").arg(missingCount);
        m_statusLabel->setText(status);
    }

    return added;
}

void ManualSeedSelector::setupUi()
{
    // The look lives in Theme:: and is installed on the QApplication in main(),
    // so this window, its dialogs and its menus all read from the same sheet.

    setWindowTitle("ROIFT GUI");
    resize(1400, 950);

    QWidget *central = new QWidget();
    setCentralWidget(central);
    QVBoxLayout *mainLayout = new QVBoxLayout(central);
    mainLayout->setSpacing(6);
    mainLayout->setContentsMargins(6, 6, 6, 6);

    // =====================================================
    // TOP TOOLBAR: global file/tool actions (was the "Files"/"Tools" ribbon)
    // =====================================================
    QToolBar *mainToolBar = addToolBar("Main");
    mainToolBar->setObjectName("mainToolBar");
    mainToolBar->setMovable(false);
    mainToolBar->setFloatable(false);

    QAction *actOpen = mainToolBar->addAction("Open");
    actOpen->setToolTip("Open an image: NIfTI, DICOM series, NumPy array or PNG/JPEG/BMP/TIFF (Ctrl+O)");
    actOpen->setShortcut(QKeySequence("Ctrl+O"));
    connect(actOpen, &QAction::triggered, this, &ManualSeedSelector::openImage);

    QAction *actOpenCsv = mainToolBar->addAction("Open CSV");
    actOpenCsv->setToolTip("Open a CSV and add the image paths listed in it");
    connect(actOpenCsv, &QAction::triggered, this, &ManualSeedSelector::openImagesFromCsv);

    QAction *actSave = mainToolBar->addAction("Save");
    actSave->setToolTip("Save current image as NIfTI");
    connect(actSave, &QAction::triggered, this, [this]()
            {
        QString f = QFileDialog::getSaveFileName(this, "Save NIfTI", "", "NIfTI files (*.nii *.nii.gz)");
        if (!f.isEmpty() && !saveImageToFile(f.toStdString()))
            QMessageBox::warning(this, "Save NIfTI", "Failed to save image."); });

    mainToolBar->addSeparator();

    QAction *actRunSR = mainToolBar->addAction("Run SR");
    actRunSR->setToolTip("Run super resolution on the current image using super_resolve_nifti.py");
    connect(actRunSR, &QAction::triggered, this, &ManualSeedSelector::runSuperResolution);

    QAction *actPostproc = mainToolBar->addAction("Postprocess Mask");
    actPostproc->setToolTip("Post-process the selected mask to remove isolated artifacts");
    connect(actPostproc, &QAction::triggered, this, &ManualSeedSelector::runMaskPostProcessing);

    mainToolBar->addSeparator();

    m_btnRuler = new QPushButton("Ruler");
    m_btnRuler->setCheckable(true);
    m_btnRuler->setIcon(makeMonochromeIcon(kRulerIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Ruler, QSize(16, 16))));
    m_btnRuler->setIconSize(QSize(16, 16));
    m_btnRuler->setToolTip("Enable the ruler tool in axial, sagittal and coronal views using physical spacing. Drag with left mouse button. Esc clears.");
    connect(m_btnRuler, &QPushButton::toggled, this, [this](bool enabled)
            { setRulerEnabled(enabled); });
    mainToolBar->addWidget(m_btnRuler);

    mainToolBar->addSeparator();

    QAction *actResetWL = mainToolBar->addAction("Reset WL");
    actResetWL->setToolTip("Reset window to full range");
    connect(actResetWL, &QAction::triggered, this, &ManualSeedSelector::resetWindowToFullRange);

    QAction *actResetZoom = mainToolBar->addAction("Reset Zoom");
    actResetZoom->setToolTip("Reset all views to default zoom (Ctrl+R)");
    actResetZoom->setShortcut(QKeySequence("Ctrl+R"));
    connect(actResetZoom, &QAction::triggered, this, [this]()
            {
        m_axialView->resetView();
        m_sagittalView->resetView();
        m_coronalView->resetView(); });

    mainToolBar->addSeparator();

    // Tools: features too specific for the sidebar, each in its own window.
    QToolButton *toolsButton = new QToolButton(this);
    toolsButton->setText("Tools");
    toolsButton->setToolTip("Specialised tools, each in its own window");
    toolsButton->setPopupMode(QToolButton::InstantPopup);
    QMenu *toolsMenu = new QMenu(toolsButton);
    QAction *actSolver = toolsMenu->addAction("Solver Network...");
    actSolver->setToolTip("Load a 1D solver network (YAML) and place it on the image");
    connect(actSolver, &QAction::triggered, this, &ManualSeedSelector::showSolverNetworkDialog);
    m_actUnloadSolver = toolsMenu->addAction("Unload Solver Network");
    m_actUnloadSolver->setToolTip("Remove the loaded network, its maps and its overlays from the viewer");
    connect(m_actUnloadSolver, &QAction::triggered, this, &ManualSeedSelector::unloadSolverNetwork);
    connect(toolsMenu, &QMenu::aboutToShow, this, [this]()
            { m_actUnloadSolver->setEnabled(solverNetworkLoaded()); });
    toolsButton->setMenu(toolsMenu);
    mainToolBar->addWidget(toolsButton);

    // Pushes About to the far end so it never sits among the tools.
    QWidget *toolBarSpacer = new QWidget(this);
    toolBarSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    mainToolBar->addWidget(toolBarSpacer);

    QAction *actAbout = mainToolBar->addAction("About");
    actAbout->setToolTip("Version and licence");
    connect(actAbout, &QAction::triggered, this, [this]()
            { UiUtils::showAboutDialog(this); });

    // =====================================================
    // LEFT TOOL SIDEBAR: scrollable column of collapsible sections.
    // Replaces the fixed-height ribbon so variable-height content (label
    // lists, mask controls) gets unlimited vertical room.
    // =====================================================
    QWidget *toolSidebarContent = new QWidget();
    QVBoxLayout *toolSidebarLayout = new QVBoxLayout(toolSidebarContent);
    toolSidebarLayout->setContentsMargins(0, 0, Theme::kRowGap, 0);
    toolSidebarLayout->setSpacing(Theme::kRowGap);

    // There is no separate tool selector. What the left button does is decided
    // by the two Drawing Mode rows below: whichever of Seeds or Mask is not Off
    // owns the click, and with both Off the views are read-only. Picking a mode
    // in one row switches the other off, so exactly one is ever live — the same
    // guarantee the old Navigate/Seeds/Mask row gave, without a second control
    // saying the same thing.

    // ---- Section: Window/Level ----
    SectionGroup *windowGroup = new SectionGroup("Window/Level");
    QGridLayout *windowGrid = new QGridLayout(windowGroup);
    windowGrid->setSpacing(4);

    m_windowSlider = new RangeSlider(Qt::Horizontal);
    m_windowSlider->setToolTip("Drag handles to adjust brightness/contrast");
    m_windowSlider->setMinimumHeight(28);
    windowGrid->addWidget(m_windowSlider, 0, 0, 1, 4);

    windowGrid->addWidget(new QLabel("WL:"), 1, 0);
    m_windowLevelSpin = new QDoubleSpinBox();
    m_windowLevelSpin->setDecimals(3);
    m_windowLevelSpin->setSingleStep(1.0);
    m_windowLevelSpin->setToolTip("Window Level");
    windowGrid->addWidget(m_windowLevelSpin, 1, 1);

    windowGrid->addWidget(new QLabel("WW:"), 1, 2);
    m_windowWidthSpin = new QDoubleSpinBox();
    m_windowWidthSpin->setDecimals(3);
    m_windowWidthSpin->setSingleStep(1.0);
    m_windowWidthSpin->setToolTip("Window Width");
    windowGrid->addWidget(m_windowWidthSpin, 1, 3);

    {
        CollapsibleSection *sec = new CollapsibleSection("Window / Level", "windowLevel");
        QVBoxLayout *secLayout = new QVBoxLayout();
        secLayout->setContentsMargins(0, 0, 0, 0);
        secLayout->setSpacing(6);
        secLayout->addWidget(windowGroup);
        sec->setContentLayout(secLayout);
        toolSidebarLayout->addWidget(sec);
        m_toolSections.push_back(sec);
    }

    // ---- Section: Seeds ----
    SectionGroup *seedModeGroup = new SectionGroup("Drawing Mode");
    QHBoxLayout *seedModeLayout = new QHBoxLayout(seedModeGroup);

    m_btnSeedDraw = new QPushButton("Draw");
    m_btnSeedDraw->setCheckable(true);
    m_btnSeedDraw->setToolTip("Draw seed points (left click)");
    seedModeLayout->addWidget(m_btnSeedDraw);

    m_btnSeedErase = new QPushButton("Erase");
    m_btnSeedErase->setCheckable(true);
    m_btnSeedErase->setToolTip("Erase seed points (left click or right click)");
    seedModeLayout->addWidget(m_btnSeedErase);

    m_btnSeedOff = new QPushButton("Off");
    m_btnSeedOff->setCheckable(true);
    m_btnSeedOff->setChecked(true);
    m_btnSeedOff->setToolTip("Leave seeds alone: left-drag scrolls slices instead");
    seedModeLayout->addWidget(m_btnSeedOff);

    QButtonGroup *seedModeButtons = new QButtonGroup(this);
    seedModeButtons->addButton(m_btnSeedOff, 0);   // mode 0 = off
    seedModeButtons->addButton(m_btnSeedDraw, 1);  // mode 1 = draw
    seedModeButtons->addButton(m_btnSeedErase, 2); // mode 2 = erase
    connect(seedModeButtons, QOverload<int>::of(&QButtonGroup::idClicked), this, [this](int id)
            { setSeedMode(id); });
    m_seedMode = 0; // default: the views are read-only until a mode is picked

    QVBoxLayout *seedsSecLayout = new QVBoxLayout();
    seedsSecLayout->setContentsMargins(0, 0, 0, 0);
    seedsSecLayout->setSpacing(6);
    seedsSecLayout->addWidget(seedModeGroup);

    // Brush group
    SectionGroup *seedBrushGroup = new SectionGroup("Brush");
    QGridLayout *seedBrushLayout = new QGridLayout(seedBrushGroup);
    seedBrushLayout->setSpacing(4);

    seedBrushLayout->addWidget(new QLabel("Radius:"), 0, 0);
    m_seedBrushSpin = new QSpinBox();
    m_seedBrushSpin->setRange(1, 50);
    m_seedBrushSpin->setValue(3);
    m_seedBrushSpin->setToolTip("Seed brush radius for erasing");
    connect(m_seedBrushSpin, QOverload<int>::of(&QSpinBox::valueChanged), [this](int r)
            { m_seedBrushRadius = r; });
    seedBrushLayout->addWidget(m_seedBrushSpin, 0, 1);

    seedBrushLayout->addWidget(new QLabel("Display spacing:"), 1, 0);
    m_seedDisplaySpacingSpin = new QSpinBox();
    m_seedDisplaySpacingSpin->setRange(1, 20);
    m_seedDisplaySpacingSpin->setValue(m_seedDisplayMinPixelSpacing);
    m_seedDisplaySpacingSpin->setSuffix(" px");
    m_seedDisplaySpacingSpin->setToolTip("Visual declutter only. 1 px shows all seeds.");
    connect(m_seedDisplaySpacingSpin, QOverload<int>::of(&QSpinBox::valueChanged), [this](int spacing)
            {
        m_seedDisplayMinPixelSpacing = std::max(1, spacing);
        updateViews(); });
    seedBrushLayout->addWidget(m_seedDisplaySpacingSpin, 1, 1);

    seedsSecLayout->addWidget(seedBrushGroup);

    // File operations group
    SectionGroup *seedFileGroup = new SectionGroup("File");
    QHBoxLayout *seedFileLayout = new QHBoxLayout(seedFileGroup);

    QPushButton *btnSeedSave = new QPushButton("Save");
    btnSeedSave->setToolTip("Save seeds to file");
    connect(btnSeedSave, &QPushButton::clicked, this, &ManualSeedSelector::saveSeeds);
    seedFileLayout->addWidget(btnSeedSave);

    QPushButton *btnSeedLoad = new QPushButton("Load");
    btnSeedLoad->setToolTip("Load seeds from file");
    connect(btnSeedLoad, &QPushButton::clicked, this, &ManualSeedSelector::loadSeeds);
    seedFileLayout->addWidget(btnSeedLoad);

    QPushButton *btnSeedClear = new QPushButton("Clear");
    btnSeedClear->setToolTip("Clear all seeds");
    connect(btnSeedClear, &QPushButton::clicked, [this]()
            {
        m_seeds.clear();
        m_seedSliceIndex.invalidate();
        m_seedSourcePath.clear();
        updateViews(); });
    seedFileLayout->addWidget(btnSeedClear);

    seedsSecLayout->addWidget(seedFileGroup);

    SectionGroup *seedGenerationGroup = new SectionGroup("Generate Seeds");
    QHBoxLayout *seedGenerationLayout = new QHBoxLayout(seedGenerationGroup);
    seedGenerationLayout->setSpacing(8);
    QPushButton *btnRunLunasSeeds = new QPushButton("LUNAS");
    btnRunLunasSeeds->setToolTip("Run src/lunas.py with --only-seeds");
    connect(btnRunLunasSeeds, &QPushButton::clicked, this, &ManualSeedSelector::runLunasSeedGeneration);
    seedGenerationLayout->addWidget(btnRunLunasSeeds);

    QPushButton *btnRunRibsSeeds = new QPushButton("Ribs");
    btnRunRibsSeeds->setToolTip("Run src/segment_ribs.py with --only-seeds");
    connect(btnRunRibsSeeds, &QPushButton::clicked, this, &ManualSeedSelector::runRibsSeedGeneration);
    seedGenerationLayout->addWidget(btnRunRibsSeeds);
    seedsSecLayout->addWidget(seedGenerationGroup);

    {
        CollapsibleSection *sec = new CollapsibleSection("Seeds", "seeds");
        sec->setContentLayout(seedsSecLayout);
        toolSidebarLayout->addWidget(sec);
        m_toolSections.push_back(sec);
    }

    // ---- Section: Mask ----
    SectionGroup *maskModeGroup = new SectionGroup("Drawing Mode");
    QVBoxLayout *maskModeColumn = new QVBoxLayout(maskModeGroup);
    QHBoxLayout *maskModeLayout = new QHBoxLayout();
    maskModeLayout->setContentsMargins(0, 0, 0, 0);
    maskModeColumn->addLayout(maskModeLayout);

    m_btnMaskDraw = new QPushButton("Draw");
    m_btnMaskDraw->setObjectName("maskDrawButton");
    m_btnMaskDraw->setCheckable(true);
    m_btnMaskDraw->setToolTip("Draw mask regions");
    maskModeLayout->addWidget(m_btnMaskDraw);

    m_btnMaskErase = new QPushButton("Erase");
    m_btnMaskErase->setObjectName("maskEraseButton");
    m_btnMaskErase->setCheckable(true);
    m_btnMaskErase->setToolTip("Erase mask regions");
    maskModeLayout->addWidget(m_btnMaskErase);

    m_btnMaskFill = new QPushButton("Fill");
    m_btnMaskFill->setObjectName("maskFillButton");
    m_btnMaskFill->setCheckable(true);
    m_btnMaskFill->setToolTip("Click to give the active label to the connected region of similar intensity under the pointer");
    maskModeLayout->addWidget(m_btnMaskFill);

    m_btnMaskOff = new QPushButton("Off");
    m_btnMaskOff->setObjectName("maskOffButton");
    m_btnMaskOff->setCheckable(true);
    m_btnMaskOff->setChecked(true);
    m_btnMaskOff->setToolTip("Disable mask editing");
    maskModeLayout->addWidget(m_btnMaskOff);

    // Which mask a stroke goes into. A mask without a file has no row in the list, so
    // without this nothing on screen says the strokes are not going into the mask shown.
    m_editedMaskLabel = new QLabel();
    m_editedMaskLabel->setObjectName("editedMaskLabel");
    m_editedMaskLabel->setWordWrap(true);
    maskModeColumn->addWidget(m_editedMaskLabel);

    QButtonGroup *maskModeButtons = new QButtonGroup(this);
    maskModeButtons->addButton(m_btnMaskOff, 0);   // mode 0 = off
    maskModeButtons->addButton(m_btnMaskDraw, 1);  // mode 1 = draw
    maskModeButtons->addButton(m_btnMaskErase, 2); // mode 2 = erase
    maskModeButtons->addButton(m_btnMaskFill, 3);  // mode 3 = fill
    connect(maskModeButtons, QOverload<int>::of(&QButtonGroup::idClicked), [this](int id)
            { setMaskMode(id); });

    QVBoxLayout *maskSecLayout = new QVBoxLayout();
    maskSecLayout->setContentsMargins(0, 0, 0, 0);
    maskSecLayout->setSpacing(6);
    maskSecLayout->addWidget(maskModeGroup);

    SectionGroup *maskHistoryGroup = new SectionGroup("History");
    QHBoxLayout *maskHistoryLayout = new QHBoxLayout(maskHistoryGroup);
    m_btnMaskUndo = new QPushButton("Undo");
    m_btnMaskUndo->setObjectName("maskUndoButton");
    connect(m_btnMaskUndo, &QPushButton::clicked, this, [this]()
            { undoMaskEdit(); });
    maskHistoryLayout->addWidget(m_btnMaskUndo);
    m_btnMaskRedo = new QPushButton("Redo");
    m_btnMaskRedo->setObjectName("maskRedoButton");
    connect(m_btnMaskRedo, &QPushButton::clicked, this, [this]()
            { redoMaskEdit(); });
    maskHistoryLayout->addWidget(m_btnMaskRedo);
    maskSecLayout->addWidget(maskHistoryGroup);
    // Window-wide, but a focused text field keeps Ctrl+Z for its own text.
    QShortcut *undoShortcut = new QShortcut(QKeySequence::Undo, this);
    connect(undoShortcut, &QShortcut::activated, this, [this]()
            { undoMaskEdit(); });
    // Ctrl+Y as well, unless the platform's Redo already is it: two shortcuts on one key
    // make the key ambiguous, and then neither fires.
    QList<QKeySequence> redoBindings = QKeySequence::keyBindings(QKeySequence::Redo);
    if (!redoBindings.contains(QKeySequence("Ctrl+Y")))
        redoBindings.append(QKeySequence("Ctrl+Y"));
    for (const QKeySequence &redoKeys : redoBindings)
    {
        QShortcut *redoShortcut = new QShortcut(redoKeys, this);
        connect(redoShortcut, &QShortcut::activated, this, [this]()
                { redoMaskEdit(); });
    }
    updateMaskUndoControls();

    m_autosaveTimer = new QTimer(this);
    m_autosaveTimer->setInterval(kMaskAutosaveIntervalMs);
    connect(m_autosaveTimer, &QTimer::timeout, this, &ManualSeedSelector::autosaveTick);
    m_autosaveTimer->start();

    // Brush group
    SectionGroup *maskBrushGroup = new SectionGroup("Brush");
    QGridLayout *maskBrushLayout = new QGridLayout(maskBrushGroup);
    maskBrushLayout->setSpacing(4);
    maskBrushLayout->setContentsMargins(8, 6, 8, 6);
    maskBrushLayout->setVerticalSpacing(6);

    maskBrushLayout->addWidget(new QLabel("Radius:"), 0, 0);
    m_brushRadiusSpin = new QDoubleSpinBox();
    m_brushRadiusSpin->setObjectName("maskBrushRadius");
    m_brushRadiusSpin->setRange(kBrushRadiusMinMm, kBrushRadiusMaxMm);
    m_brushRadiusSpin->setDecimals(1);
    m_brushRadiusSpin->setSingleStep(0.5);
    m_brushRadiusSpin->setSuffix(" mm");
    m_brushRadiusSpin->setValue(m_brushRadiusMm);
    m_brushRadiusSpin->setToolTip("Brush radius in millimetres; Ctrl+wheel over a view changes it while painting");
    connect(m_brushRadiusSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double mm)
            { setBrushRadiusMm(mm); });
    maskBrushLayout->addWidget(m_brushRadiusSpin, 0, 1);
    m_brushSphereCheck = new QCheckBox("Ball");
    m_brushSphereCheck->setObjectName("maskBrushSphere");
    m_brushSphereCheck->setToolTip("Paint a ball through the neighbouring slices instead of a disc on this one");
    connect(m_brushSphereCheck, &QCheckBox::toggled, this, [this](bool on)
            { setBrushSphere(on); });
    maskBrushLayout->addWidget(m_brushSphereCheck, 0, 2);

    maskBrushLayout->addWidget(new QLabel("Opacity:"), 1, 0);
    m_maskOpacitySlider = new QSlider(Qt::Horizontal);
    m_maskOpacitySlider->setRange(0, 100);
    m_maskOpacitySlider->setValue(50);
    m_maskOpacitySlider->setSingleStep(1);
    m_maskOpacitySlider->setPageStep(10);
    m_maskOpacitySlider->setSizePolicy(QSizePolicy::Expanding,
                                       QSizePolicy::Fixed);
    m_maskOpacitySlider->setToolTip("Mask overlay opacity");

    QLabel *opacityValue = new QLabel("50%");
    opacityValue->setMinimumWidth(36);
    opacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    connect(m_maskOpacitySlider, &QSlider::valueChanged, [this, opacityValue](int v)
            {
        m_maskOpacity = float(v) / 100.0f;
        opacityValue->setText(QString("%1%").arg(v));
        updateViews(); });
    maskBrushLayout->addWidget(m_maskOpacitySlider, 1, 1);
    maskBrushLayout->addWidget(opacityValue, 1, 2);

    maskBrushLayout->addWidget(new QLabel("Over:"), 2, 0);
    m_paintOverCombo = new QComboBox();
    m_paintOverCombo->setObjectName("paintOverCombo");
    m_paintOverCombo->addItem("Any unlocked label", int(PaintOver::AnyUnlocked));
    m_paintOverCombo->addItem("Background only", int(PaintOver::Background));
    m_paintOverCombo->addItem("One label", int(PaintOver::OneLabel));
    m_paintOverCombo->setToolTip("What a brush stroke may paint over, besides its own label. Locked labels are never painted over");
    maskBrushLayout->addWidget(m_paintOverCombo, 2, 1);
    m_paintOverLabelSpin = new QSpinBox();
    m_paintOverLabelSpin->setObjectName("paintOverLabel");
    m_paintOverLabelSpin->setRange(0, 65535);
    m_paintOverLabelSpin->setEnabled(false);
    m_paintOverLabelSpin->setToolTip("The one label a stroke may paint over");
    maskBrushLayout->addWidget(m_paintOverLabelSpin, 2, 2);

    maskBrushLayout->addWidget(new QLabel("Fill \u00b1:"), 3, 0);
    m_fillToleranceSpin = new QDoubleSpinBox();
    m_fillToleranceSpin->setObjectName("fillTolerance");
    m_fillToleranceSpin->setRange(0.0, 1e6);
    m_fillToleranceSpin->setDecimals(1);
    m_fillToleranceSpin->setSingleStep(10.0);
    m_fillToleranceSpin->setValue(m_fillTolerance);
    m_fillToleranceSpin->setToolTip("Fill spreads to voxels within this much of the clicked voxel's intensity (image units, HU on CT); Ball spreads it in 3D");
    connect(m_fillToleranceSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double t)
            { m_fillTolerance = t; });
    maskBrushLayout->addWidget(m_fillToleranceSpin, 3, 1);

    m_maskOutlineCheck = new QCheckBox("Outlines only");
    m_maskOutlineCheck->setObjectName("maskOutlineOnly");
    m_maskOutlineCheck->setToolTip("Draw only the edge of each label in the slice views (O)");
    connect(m_maskOutlineCheck, &QCheckBox::toggled, this, [this](bool on)
            { setMaskOutlineOnly(on); });
    maskBrushLayout->addWidget(m_maskOutlineCheck, 4, 0, 1, 3);
    QShortcut *outlineShortcut = new QShortcut(QKeySequence(Qt::Key_O), this);
    connect(outlineShortcut, &QShortcut::activated, this, [this]()
            { setMaskOutlineOnly(!m_maskOutlineOnly); });
    connect(m_paintOverCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int)
            { setPaintOver(static_cast<PaintOver>(m_paintOverCombo->currentData().toInt()), m_paintOverLabelSpin->value()); });
    connect(m_paintOverLabelSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value)
            {
        if (m_paintOver == PaintOver::OneLabel)
            m_paintOverLabel = value; });

    maskSecLayout->addWidget(maskBrushGroup);

    // 3D view display group: opacity of the rendered 3D mask surface.
    SectionGroup *mask3DGroup = new SectionGroup("3D View");
    QGridLayout *mask3DLayout = new QGridLayout(mask3DGroup);
    mask3DLayout->setSpacing(4);
    mask3DLayout->setContentsMargins(8, 6, 8, 6);

    mask3DLayout->addWidget(new QLabel("Opacity:"), 0, 0);
    QSlider *mask3DOpacitySlider = new QSlider(Qt::Horizontal);
    mask3DOpacitySlider->setRange(0, 100);
    mask3DOpacitySlider->setValue(40); // matches Mask3DView's default opacity (0.4)
    mask3DOpacitySlider->setSingleStep(1);
    mask3DOpacitySlider->setPageStep(10);
    mask3DOpacitySlider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    mask3DOpacitySlider->setToolTip("Opacity of the 3D mask surface");

    QLabel *mask3DOpacityValue = new QLabel("40%");
    mask3DOpacityValue->setMinimumWidth(36);
    mask3DOpacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    connect(mask3DOpacitySlider, &QSlider::valueChanged, this, [this, mask3DOpacityValue](int v)
            {
        mask3DOpacityValue->setText(QString("%1%").arg(v));
        if (m_mask3DView)
            m_mask3DView->setMaskOpacity(float(v) / 100.0f); });
    mask3DLayout->addWidget(mask3DOpacitySlider, 0, 1);
    mask3DLayout->addWidget(mask3DOpacityValue, 0, 2);

    maskSecLayout->addWidget(mask3DGroup);

    // File operations group
    SectionGroup *maskFileGroup = new SectionGroup("File");
    QHBoxLayout *maskFileLayout = new QHBoxLayout(maskFileGroup);

    QPushButton *btnMaskSave = new QPushButton("Save");
    btnMaskSave->setToolTip("Save mask to NIfTI, or to a PNG label image for a one-slice image");
    connect(btnMaskSave, &QPushButton::clicked, [this]()
            {
        saveMaskToFile(); });
    maskFileLayout->addWidget(btnMaskSave);

    QPushButton *btnMaskLoad = new QPushButton("Load");
    btnMaskLoad->setToolTip("Load mask from NIfTI, NumPy or a raster label image (PNG, BMP, TIFF)");
    connect(btnMaskLoad, &QPushButton::clicked, [this]()
            {
        QString f = QFileDialog::getOpenFileName(this, "Open Mask", "",
                                                 maskOpenFileFilter());
        if (!f.isEmpty()) {
            // Opening a mask by hand is a request to look at it, so it does not
            // wait for its eye the way selecting a listed mask does.
            if (loadMaskFromFile(f.toStdString()))
                setActiveMaskVisible();
            updateViews();
        } });
    maskFileLayout->addWidget(btnMaskLoad);

    QPushButton *btnMaskClear = new QPushButton("Clear");
    btnMaskClear->setObjectName("maskClearButton");
    btnMaskClear->setToolTip("Clear mask (undoable)");
    connect(btnMaskClear, &QPushButton::clicked, [this]()
            {
        cleanMask();
        updateViews(); });
    maskFileLayout->addWidget(btnMaskClear);

    QPushButton *btnMaskThreshold = new QPushButton("Threshold");
    btnMaskThreshold->setToolTip("Remove mask voxels using the current image intensity threshold");
    connect(btnMaskThreshold, &QPushButton::clicked, this, &ManualSeedSelector::filterActiveMaskByThreshold);
    maskFileLayout->addWidget(btnMaskThreshold);

    maskSecLayout->addWidget(maskFileGroup);

    {
        CollapsibleSection *sec = new CollapsibleSection("Mask", "mask");
        sec->setContentLayout(maskSecLayout);
        toolSidebarLayout->addWidget(sec);
        m_toolSections.push_back(sec);
    }

    // ---- Section: Labels (mask-label visibility filter) ----
    // One row per label of the edited mask or of the loaded label table; see refreshLabelPanel.
    {
        m_maskLabelSection = new CollapsibleSection("Labels", "labels");
        QVBoxLayout *labelsLayout = new QVBoxLayout();
        labelsLayout->setContentsMargins(0, 0, 0, 0);
        labelsLayout->setSpacing(6);

        QHBoxLayout *maskLabelButtons = new QHBoxLayout();
        QPushButton *btnLabelsAll = new QPushButton("All");
        btnLabelsAll->setToolTip("Show all mask labels");
        connect(btnLabelsAll, &QPushButton::clicked, this, [this]()
                { setAllMaskLabelsVisible(true); });
        QPushButton *btnLabelsNone = new QPushButton("None");
        btnLabelsNone->setToolTip("Hide all mask labels");
        connect(btnLabelsNone, &QPushButton::clicked, this, [this]()
                { setAllMaskLabelsVisible(false); });
        maskLabelButtons->addWidget(btnLabelsAll);
        maskLabelButtons->addWidget(btnLabelsNone);
        QPushButton *btnLabelTable = new QPushButton("Names...");
        btnLabelTable->setObjectName("labelTableButton");
        btnLabelTable->setToolTip("Load label names from an nnU-Net dataset.json or an ITK-SNAP label file");
        connect(btnLabelTable, &QPushButton::clicked, this, [this]()
                {
            const QString path = QFileDialog::getOpenFileName(this, "Label Names", "",
                                                              "Label tables (*.json *.txt *.label);;All files (*)");
            if (path.isEmpty())
                return;
            QString error;
            if (!loadLabelTable(path, &error))
                QMessageBox::warning(this, "Label Names", error); });
        maskLabelButtons->addWidget(btnLabelTable);
        QToolButton *labelTools = new QToolButton();
        labelTools->setObjectName("labelToolsButton");
        labelTools->setText("Tools");
        labelTools->setToolTip("Operations on the active label of the edited mask; each is one undo step");
        labelTools->setPopupMode(QToolButton::InstantPopup);
        QMenu *labelToolsMenu = new QMenu(labelTools);
        connect(labelToolsMenu, &QMenu::aboutToShow, this, [this, labelToolsMenu]()
                {
            labelToolsMenu->clear();
            const int label = activeLabel();
            const QString name = labelDisplayName(label);
            labelToolsMenu->addAction(QString("Pieces of %1").arg(name), this, [this, label]()
                                      { showLabelPieces(label); });
            labelToolsMenu->addAction(QString("Remove small pieces of %1...").arg(name), this, [this, label]()
                                      {
                bool ok = false;
                const double mm3 = QInputDialog::getDouble(this, "Remove small pieces",
                                                           "Pieces up to this volume become background (mm³):",
                                                           10.0, 0.0, 1e9, 2, &ok);
                if (ok)
                    removeLabelIslands(label, mm3); });
            labelToolsMenu->addAction(QString("Keep only the largest piece of %1").arg(name), this, [this, label]()
                                      { keepLargestPiece(label); });
            labelToolsMenu->addSeparator();
            labelToolsMenu->addAction(QString("Fill holes of %1").arg(name), this, [this, label]()
                                      { fillLabelHoles(label, -1); });
            labelToolsMenu->addAction(QString("Fill holes of %1 on every axial slice").arg(name), this, [this, label]()
                                      { fillLabelHoles(label, 2); });
            labelToolsMenu->addAction(QString("Grow %1 by one voxel").arg(name), this, [this, label]()
                                      { growLabel(label); });
            labelToolsMenu->addAction(QString("Shrink %1 by one voxel").arg(name), this, [this, label]()
                                      { shrinkLabel(label); });
            labelToolsMenu->addAction(QString("Smooth %1").arg(name), this, [this, label]()
                                      { smoothLabel(label); });
            labelToolsMenu->addSeparator();
            const std::pair<const char *, int> fillAxes[] = {{"axial", 2}, {"coronal", 1}, {"sagittal", 0}};
            for (const auto &[axisName, axis] : fillAxes)
            {
                const int normal = axis;
                labelToolsMenu->addAction(QString("Fill between %1 slices of %2").arg(axisName, name), this,
                                          [this, label, normal]()
                                          { fillBetweenSlices(label, normal); });
            }
            labelToolsMenu->addSeparator();
            labelToolsMenu->addAction(QString("Swap %1 with...").arg(name), this, [this, label]()
                                      {
                bool ok = false;
                const int other = QInputDialog::getInt(this, "Swap labels", QString("Swap %1 with label:").arg(labelDisplayName(label)),
                                                       label, 1, 65535, 1, &ok);
                if (ok)
                    swapLabels(label, other); });
            labelToolsMenu->addAction(QString("Merge %1 into...").arg(name), this, [this, label]()
                                      {
                bool ok = false;
                const int other = QInputDialog::getInt(this, "Merge labels", QString("Every voxel of %1 becomes label:").arg(labelDisplayName(label)),
                                                       0, 0, 65535, 1, &ok);
                if (ok)
                    mergeLabelInto(label, other); }); });
        labelTools->setMenu(labelToolsMenu);
        maskLabelButtons->addWidget(labelTools);
        labelsLayout->addLayout(maskLabelButtons);

        m_labelFilterEdit = new QLineEdit();
        m_labelFilterEdit->setObjectName("labelFilter");
        m_labelFilterEdit->setPlaceholderText("Find: name or number, Enter to paint with it");
        m_labelFilterEdit->setClearButtonEnabled(true);
        connect(m_labelFilterEdit, &QLineEdit::textChanged, this, &ManualSeedSelector::filterLabelRows);
        connect(m_labelFilterEdit, &QLineEdit::returnPressed, this, &ManualSeedSelector::pickFilteredLabel);
        labelsLayout->addWidget(m_labelFilterEdit);

        m_labelTree = new QTreeWidget();
        m_labelTree->setObjectName("labelTable");
        m_labelTree->setColumnCount(kLabelColumnCount);
        m_labelTree->setHeaderLabels({"Show", "Lock", "Label", "Name", "Voxels"});
        m_labelTree->setRootIsDecorated(false);
        m_labelTree->setUniformRowHeights(true);
        m_labelTree->setSelectionMode(QAbstractItemView::SingleSelection);
        m_labelTree->setMinimumHeight(160);
        m_labelTree->setToolTip("Click a row to paint with its label. Show hides or shows it; Lock keeps every voxel of it as it is");
        connect(m_labelTree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column)
                {
            const int label = item->data(kLabelValueColumn, Qt::UserRole).toInt();
            if (column == kLabelLockColumn)
            {
                setLabelLocked(label, item->checkState(kLabelLockColumn) == Qt::Checked);
                return;
            }
            if (column != kLabelShowColumn)
                return;
            m_maskLabelVisibility[label] = (item->checkState(kLabelShowColumn) == Qt::Checked);
            apply3DLabelVisibility();
            updateViews(); });
        connect(m_labelTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *item, int column)
                {
            if (item && column != kLabelShowColumn && column != kLabelLockColumn)
                setActiveLabel(item->data(kLabelValueColumn, Qt::UserRole).toInt()); });
        labelsLayout->addWidget(m_labelTree);

        // Find a label from anywhere in the window.
        QShortcut *findLabel = new QShortcut(QKeySequence::Find, this);
        connect(findLabel, &QShortcut::activated, this, [this]()
                {
            if (m_maskLabelSection)
                m_maskLabelSection->setExpanded(true);
            m_labelFilterEdit->setFocus();
            m_labelFilterEdit->selectAll(); });

        m_maskLabelSection->setContentLayout(labelsLayout);
        // A mask with dozens of labels needs a taller table than its natural height.
        m_maskLabelSection->setResizable(true);
        toolSidebarLayout->addWidget(m_maskLabelSection);
        m_toolSections.push_back(m_maskLabelSection);

        // The label names of the last session, when that file is still there.
        const QString labelTablePath = QSettings().value("labels/tablePath").toString();
        if (!labelTablePath.isEmpty() && QFileInfo::exists(labelTablePath) &&
            !m_labelTable.load(labelTablePath, nullptr))
            m_labelTable.clear();
        refreshLabelPanel();
        updateActiveLabelName();
    }

    // ---- Section: Segmentation ----
    QVBoxLayout *segSecLayout = new QVBoxLayout();
    segSecLayout->setContentsMargins(0, 0, 0, 0);
    segSecLayout->setSpacing(6);

    // Parameters group — stacked vertically (core params above method) now that
    // the sidebar gives full height; no longer constrained to a 120px ribbon.
    SectionGroup *paramsGroup = new SectionGroup("Parameters");
    QVBoxLayout *paramsColumns = new QVBoxLayout(paramsGroup);
    paramsColumns->setSpacing(8);
    paramsColumns->setContentsMargins(6, 4, 6, 4);

    // Left column: Mode, Polarity, Relax iters, Percentile
    QGridLayout *leftGrid = new QGridLayout();
    leftGrid->setSpacing(2);
    leftGrid->setContentsMargins(0, 0, 0, 0);

    leftGrid->addWidget(new QLabel("Scope:"), 0, 0);
    m_scopeCombo = new QComboBox();
    m_scopeCombo->setObjectName("segmentationScope");
    m_scopeCombo->addItem("Volume");
    m_scopeCombo->addItem("Current slice");
    m_scopeCombo->setToolTip("Volume segments the whole image. Current slice segments only the slice shown in the chosen plane "
                             "and writes the result into that slice of the edited mask.");
    leftGrid->addWidget(m_scopeCombo, 0, 1, 1, 2);

    leftGrid->addWidget(new QLabel("Plane:"), 1, 0);
    m_planeCombo = new QComboBox();
    m_planeCombo->setObjectName("segmentationPlane");
    m_planeCombo->addItem("Axial");
    m_planeCombo->addItem("Sagittal");
    m_planeCombo->addItem("Coronal");
    m_planeCombo->setToolTip("The view whose current slice is segmented.");
    leftGrid->addWidget(m_planeCombo, 1, 1, 1, 2);

    m_planeBorderBox = new QCheckBox("Background on the plane border");
    m_planeBorderBox->setObjectName("planeBorderBackground");
    m_planeBorderBox->setChecked(true);
    m_planeBorderBox->setToolTip("Seed background on every edge pixel of the slice. "
                                 "Turn it off when the structure touches the edge of the plane.");
    leftGrid->addWidget(m_planeBorderBox, 2, 0, 1, 3);

    leftGrid->addWidget(new QLabel("Mode:"), 3, 0);
    m_segmentationModeCombo = new QComboBox();
    m_segmentationModeCombo->setObjectName("segmentationMode");
    m_segmentationModeCombo->addItem("Multi-label");
    m_segmentationModeCombo->addItem("Legacy binary");
    m_segmentationModeCombo->setToolTip("Multi-label runs all labels in one execution. Legacy binary restores the original internal-versus-external workflow.");
    leftGrid->addWidget(m_segmentationModeCombo, 3, 1, 1, 2);

    leftGrid->addWidget(new QLabel("Polarity:"), 4, 0);
    m_polSlider = new QSlider(Qt::Horizontal);
    m_polSlider->setRange(-100, 100);
    m_polSlider->setValue(100);
    m_polSlider->setToolTip("+1.0=bright inside, -1.0=dark inside");
    leftGrid->addWidget(m_polSlider, 4, 1);
    m_polValue = new QLabel("1.00");
    m_polValue->setMinimumWidth(32);
    leftGrid->addWidget(m_polValue, 4, 2);

    leftGrid->addWidget(new QLabel("Relax:"), 5, 0);
    m_niterSlider = new QSlider(Qt::Horizontal);
    m_niterSlider->setRange(0, 100);
    m_niterSlider->setValue(0);
    m_niterSlider->setToolTip("Relaxation iterations");
    leftGrid->addWidget(m_niterSlider, 5, 1);
    m_niterValue = new QLabel("0");
    m_niterValue->setMinimumWidth(32);
    leftGrid->addWidget(m_niterValue, 5, 2);

    leftGrid->addWidget(new QLabel("Pctile:"), 6, 0);
    m_percSlider = new QSlider(Qt::Horizontal);
    m_percSlider->setRange(0, 100);
    m_percSlider->setValue(0);
    m_percSlider->setToolTip("Arc-weight percentile threshold");
    leftGrid->addWidget(m_percSlider, 6, 1);
    m_percValue = new QLabel("0");
    m_percValue->setMinimumWidth(32);
    leftGrid->addWidget(m_percValue, 6, 2);

    connect(m_polSlider, &QSlider::valueChanged, [this](int v)
            { m_polValue->setText(QString::number(v / 100.0, 'f', 2)); });
    connect(m_niterSlider, &QSlider::valueChanged, [this](int v)
            { m_niterValue->setText(QString::number(v)); });
    connect(m_percSlider, &QSlider::valueChanged, [this](int v)
            { m_percValue->setText(QString::number(v)); });

    paramsColumns->addLayout(leftGrid, 1);

    // Right column: Method + conditional Alpha/Sigma
    QGridLayout *rightGrid = new QGridLayout();
    rightGrid->setSpacing(2);
    rightGrid->setContentsMargins(0, 0, 0, 0);

    rightGrid->addWidget(new QLabel("Method:"), 0, 0);
    m_methodCombo = new QComboBox();
    m_methodCombo->setObjectName("segmentationMethod");
    m_methodCombo->addItem("Standard OIFT");           // index 0
    m_methodCombo->addItem("Gradient Weight (1A)");    // index 1
    m_methodCombo->addItem("Gaussian RBF Relax (1B)"); // index 2
    m_methodCombo->addItem("Coarse-to-Fine (1C)");     // index 3
    m_methodCombo->addItem("26-Connectivity (1D)");    // index 4
    m_methodCombo->addItem("Geodesic Seeds (1E)");     // index 5
    m_methodCombo->setToolTip(
        "Standard: baseline oiftrelax\n"
        "Gradient Weight: blends intensity diff with Sobel gradient magnitude (alpha param)\n"
        "Gaussian RBF: replaces 8th-power relaxation with exp(-diff\u00b2/\u03c3\u00b2)\n"
        "Coarse-to-Fine: runs OIFT at 2\u00d7 downsampled then refines at full res\n"
        "26-Connectivity: uses diagonal neighbors (26-connected vs 6-connected)\n"
        "Geodesic Seeds: distance-aware boundary seed placement");
    rightGrid->addWidget(m_methodCombo, 0, 1);

    // Alpha param (only for Gradient Weight)
    m_alphaLabel = new QLabel("Alpha:");
    rightGrid->addWidget(m_alphaLabel, 1, 0);
    m_alphaSpin = new QDoubleSpinBox();
    m_alphaSpin->setObjectName("segmentationAlpha");
    m_alphaSpin->setRange(0.0, 1.0);
    m_alphaSpin->setSingleStep(0.05);
    m_alphaSpin->setValue(0.5);
    m_alphaSpin->setToolTip("Blend factor: alpha*|I(p)-I(q)| + (1-alpha)*gradient_avg");
    rightGrid->addWidget(m_alphaSpin, 1, 1);

    // Sigma param (only for Gaussian RBF)
    m_sigmaLabel = new QLabel("Sigma:");
    rightGrid->addWidget(m_sigmaLabel, 2, 0);
    m_sigmaSpin = new QDoubleSpinBox();
    m_sigmaSpin->setObjectName("segmentationSigma");
    m_sigmaSpin->setRange(0.0, 10000.0);
    m_sigmaSpin->setSingleStep(1.0);
    m_sigmaSpin->setValue(0.0);
    m_sigmaSpin->setToolTip("Gaussian RBF bandwidth. 0 = auto-estimate from image std dev.");
    rightGrid->addWidget(m_sigmaSpin, 2, 1);

    // Smoothing: Gaussian pre-smoothing passes (Standard OIFT only). Fewer passes
    // preserve thin tubular structures (e.g. distal airways/vessels) that the
    // default double blur erases before the boundary competition runs.
    m_blurLabel = new QLabel("Smoothing:");
    rightGrid->addWidget(m_blurLabel, 3, 0);
    m_blurCombo = new QComboBox();
    m_blurCombo->setObjectName("segmentationSmoothing");
    m_blurCombo->addItem("Default (2×)", QVariant(2)); // index 0 -> 2 passes (historical)
    m_blurCombo->addItem("Light (1×)", QVariant(1));   // index 1 -> 1 pass
    m_blurCombo->addItem("None (sharp)", QVariant(0));      // index 2 -> 0 passes
    m_blurCombo->setToolTip(
        "Gaussian pre-smoothing passes before OIFT.\n"
        "Default (2×): historical behavior, robust on blobby organs.\n"
        "Light / None: preserve thin tubular structures (airways, vessels)\n"
        "that the double blur washes out. Standard OIFT (CPU) only.");
    rightGrid->addWidget(m_blurCombo, 3, 1);

    rightGrid->setRowStretch(4, 1); // push content up

    // Show/hide alpha/sigma and disable GPU based on method selection
    connect(m_methodCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            [this](int idx) {
                updateMethodParamRows();
                if (m_useGPUBox) {
                    if (idx > 0) {
                        m_useGPUBox->setChecked(false);
                        m_useGPUBox->setEnabled(false);
                    } else {
                        m_useGPUBox->setEnabled(true);
                    }
                }
            });

    paramsColumns->addLayout(rightGrid, 1);
    // Only once the grid has a parent: setVisible(true) on a parentless widget
    // opens it as a window, and on GNOME each window's unused activation token
    // holds a busy cursor for 15 s.
    updateMethodParamRows();

    segSecLayout->addWidget(paramsGroup);

    // Options group
    SectionGroup *optionsGroup = new SectionGroup("Batch Options");
    QVBoxLayout *optionsLayout = new QVBoxLayout(optionsGroup);
    optionsLayout->setSpacing(4);

    m_segmentAllBox = new QCheckBox("Batch per label");
    m_segmentAllBox->setObjectName("segmentAll");
    m_segmentAllBox->setToolTip("Run one binary segmentation per label and merge the outputs into a multilabel mask.");
    optionsLayout->addWidget(m_segmentAllBox);

    m_polSweepBox = new QCheckBox("Polarity sweep");
    m_polSweepBox->setObjectName("polaritySweep");
    m_polSweepBox->setToolTip("Test polarity range -1.0 to +1.0");
    optionsLayout->addWidget(m_polSweepBox);

    m_useGPUBox = new QCheckBox("Use GPU");
    m_useGPUBox->setObjectName("useGpu");
    m_useGPUBox->setToolTip("Use GPU acceleration");
    optionsLayout->addWidget(m_useGPUBox);

    // GPU always uses additive (shortest path) cost — no combo needed

    connect(m_segmentAllBox, &QCheckBox::toggled, [this](bool on)
            {
        m_polSweepBox->setChecked(false);
        m_polSweepBox->setEnabled(!on);
        if (m_segmentationModeCombo)
            m_segmentationModeCombo->setEnabled(!on); });

    // Only a choice made while a volume is loaded is remembered; the forced one-slice
    // values are set with signals blocked.
    connect(m_scopeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index)
            {
        if (!isPlanarImage())
            m_volumeScopeIndex = index;
        updateSegmentationScopeControls(); });
    connect(m_planeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index)
            {
        if (!isPlanarImage())
            m_volumePlaneIndex = index; });
    updateSegmentationScopeControls();

    segSecLayout->addWidget(optionsGroup);

    // Run button
    SectionGroup *runGroup = new SectionGroup("Execute");
    QVBoxLayout *runLayout = new QVBoxLayout(runGroup);

    m_btnRunSegment = new QPushButton("Run");
    m_btnRunSegment->setObjectName("runButton");
    m_btnRunSegment->setAccessibleName("Run segmentation");
    m_btnRunSegment->setToolTip("Start ROIFT segmentation (Ctrl+Shift+S)");
    m_btnRunSegment->setShortcut(QKeySequence("Ctrl+Shift+S"));
    connect(m_btnRunSegment, &QPushButton::clicked, [this]()
            {
        if (segmentCurrentSliceOnly())
            segmentCurrentSlice();
        else
            SegmentationRunner::runSegmentation(this); });
    runLayout->addWidget(m_btnRunSegment);

    segSecLayout->addWidget(runGroup);

    {
        CollapsibleSection *sec = new CollapsibleSection("Segmentation", "segmentation");
        sec->setContentLayout(segSecLayout);
        toolSidebarLayout->addWidget(sec);
        m_toolSections.push_back(sec);
    }

    // ---- Section: Vessel Graph ----
    QVBoxLayout *vgraphSecLayout = new QVBoxLayout();
    vgraphSecLayout->setContentsMargins(0, 0, 0, 0);
    vgraphSecLayout->setSpacing(6);

    QLabel *vgraphHint = new QLabel("Morse centreline rooted at the last seed.");
    vgraphHint->setWordWrap(true);
    Theme::applyHintStyle(vgraphHint);
    vgraphSecLayout->addWidget(vgraphHint);

    SectionGroup *vgraphParamsGroup = new SectionGroup("Parameters");
    QGridLayout *vgraphParamsLayout = new QGridLayout(vgraphParamsGroup);
    vgraphParamsLayout->setSpacing(4);
    vgraphParamsLayout->setContentsMargins(8, 6, 8, 6);

    vgraphParamsLayout->addWidget(new QLabel("Domain:"), 0, 0);
    m_vgraphDomainCombo = new QComboBox();
    m_vgraphDomainCombo->addItem("Current mask", "mask");
    m_vgraphDomainCombo->addItem("Segment from CT", "ct");
    m_vgraphDomainCombo->setToolTip(
        "Current mask: graph the mask already loaded.\n"
        "Segment from CT: generate 3D vessel seeds and run oiftrelax first (minutes).");
    connect(m_vgraphDomainCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            [this, vgraphHint](int)
            {
        const bool fromCt = m_vgraphDomainCombo->currentData().toString() == "ct";
        vgraphHint->setText(fromCt
            ? "Segments the vessels out of the CT (3D seeds + oiftrelax, minutes), then graphs "
              "the component under the last seed."
            : "Morse centreline rooted at the last seed."); });
    vgraphParamsLayout->addWidget(m_vgraphDomainCombo, 0, 1);

    vgraphParamsLayout->addWidget(new QLabel("Min branch:"), 1, 0);
    m_vgraphDeltaSpin = new QDoubleSpinBox();
    m_vgraphDeltaSpin->setRange(0.0, 500.0);
    m_vgraphDeltaSpin->setDecimals(1);
    m_vgraphDeltaSpin->setSingleStep(1.0);
    m_vgraphDeltaSpin->setValue(10.0);
    m_vgraphDeltaSpin->setSuffix(" mm");
    m_vgraphDeltaSpin->setToolTip("Persistence threshold: branches shorter than this are pruned.");
    vgraphParamsLayout->addWidget(m_vgraphDeltaSpin, 1, 1);

    vgraphParamsLayout->addWidget(new QLabel("Centring p:"), 2, 0);
    m_vgraphCenteringSpin = new QDoubleSpinBox();
    m_vgraphCenteringSpin->setRange(0.0, 8.0);
    m_vgraphCenteringSpin->setDecimals(1);
    m_vgraphCenteringSpin->setSingleStep(0.5);
    m_vgraphCenteringSpin->setValue(3.0);
    m_vgraphCenteringSpin->setToolTip("Cost = step / radius^p. 0 = euclidean geodesic; high p hugs the centreline.");
    vgraphParamsLayout->addWidget(m_vgraphCenteringSpin, 2, 1);

    vgraphParamsLayout->addWidget(new QLabel("Labels:"), 3, 0);
    m_vgraphLabelModeCombo = new QComboBox();
    m_vgraphLabelModeCombo->addItem("Per branch", "branch");
    m_vgraphLabelModeCombo->addItem("Per generation", "generation");
    m_vgraphLabelModeCombo->addItem("Binary", "binary");
    m_vgraphLabelModeCombo->setToolTip("How the reached voxels are coloured.");
    vgraphParamsLayout->addWidget(m_vgraphLabelModeCombo, 3, 1);

    m_vgraphCenterlineBox = new QCheckBox("Also save centreline");
    m_vgraphCenterlineBox->setToolTip("Write the 1-voxel-wide pruned tree as a second mask.");
    vgraphParamsLayout->addWidget(m_vgraphCenterlineBox, 4, 0, 1, 2);

    vgraphSecLayout->addWidget(vgraphParamsGroup);

    m_btnRunVesselGraph = new QPushButton("Run Vessel Graph");
    m_btnRunVesselGraph->setObjectName("runButton");
    m_btnRunVesselGraph->setToolTip("Run src/vessels/cli/vessel_graph.py on the current mask (Ctrl+Shift+G)");
    m_btnRunVesselGraph->setShortcut(QKeySequence("Ctrl+Shift+G"));
    connect(m_btnRunVesselGraph, &QPushButton::clicked, this, &ManualSeedSelector::runVesselGraph);
    vgraphSecLayout->addWidget(m_btnRunVesselGraph);

    {
        CollapsibleSection *sec = new CollapsibleSection("Vessel Graph", "vesselGraph");
        sec->setContentLayout(vgraphSecLayout);
        toolSidebarLayout->addWidget(sec);
        m_toolSections.push_back(sec);
    }

    // Tools > Solver Network. Built now and kept hidden, so its state lives as long as the window.
    m_solverDialog = new QDialog(this);
    m_solverDialog->setWindowTitle("Solver Network");
    m_solverDialog->setModal(false);
    m_solverDialog->setLayout(buildSolverNetworkSection());
    m_solverDialog->layout()->setContentsMargins(12, 12, 12, 12);
    m_solverDialog->resize(460, 780);

    toolSidebarLayout->addStretch();

    // Wrap the section column in a scroll area so the whole tool panel scrolls
    // when content exceeds the window height.
    QScrollArea *toolSidebar = new QScrollArea();
    toolSidebar->setObjectName("toolSidebar");
    toolSidebar->setWidgetResizable(true);
    toolSidebar->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    toolSidebar->setFrameShape(QFrame::NoFrame);
    toolSidebar->setWidget(toolSidebarContent);
    // Wide enough that a two-field row (WL/WW, radius + value) fits without the
    // section card clipping it; the splitter can still be dragged narrower.
    toolSidebar->setMinimumWidth(250);

    // =====================================================
    // MAIN CONTENT: Tool sidebar + View Grid + Data sidebar (resizable)
    // =====================================================
    m_contentSplitter = new QSplitter(Qt::Horizontal);
    QSplitter *contentSplitter = m_contentSplitter;
    contentSplitter->setObjectName("contentSplitter");
    contentSplitter->setChildrenCollapsible(true);
    contentSplitter->setHandleWidth(8);

    // Left: collapsible tool sidebar (built above).
    contentSplitter->addWidget(toolSidebar);

    // =====================================================
    // CENTER: 2x2 View Grid
    // =====================================================
    m_viewGrid = new QGridLayout();
    m_axialView = new OrthogonalView();
    m_axialView->setObjectName("axialView");
    m_sagittalView = new OrthogonalView();
    m_sagittalView->setObjectName("sagittalView");
    m_coronalView = new OrthogonalView();
    // Ctrl+wheel resizes the brush while the mask brush is up; otherwise the wheel zooms.
    for (OrthogonalView *view : {m_axialView, m_sagittalView, m_coronalView})
    {
        view->setWheelHandler([this, view](int steps, Qt::KeyboardModifiers modifiers)
                              {
            if (!(modifiers & Qt::ControlModifier) || !isMaskTabActive() || m_maskMode == 0)
                return false;
            setBrushRadiusMm(m_brushRadiusMm * std::pow(1.1, steps));
            if (m_statusLabel)
                m_statusLabel->setText(QString("Brush radius %1 mm").arg(m_brushRadiusMm, 0, 'f', 1));
            view->update();
            return true; });
    }
    m_coronalView->setObjectName("coronalView");
    m_mask3DView = new Mask3DView();

    // Slice navigation now lives inside each view panel so it is always visible.
    m_axialSlider = new QSlider(Qt::Horizontal);
    m_axialSlider->setObjectName("axialSlider");
    m_axialSlider->setToolTip("Axial slice (W/S keys)");
    m_sagittalSlider = new QSlider(Qt::Horizontal);
    m_sagittalSlider->setObjectName("sagittalSlider");
    m_sagittalSlider->setToolTip("Sagittal slice (A/D keys)");
    m_coronalSlider = new QSlider(Qt::Horizontal);
    m_coronalSlider->setObjectName("coronalSlider");
    m_coronalSlider->setToolTip("Coronal slice (Q/E keys)");

    m_axialLabel = new QLabel("Axial: 0/0");
    m_sagittalLabel = new QLabel("Sagittal: 0/0");
    m_coronalLabel = new QLabel("Coronal: 0/0");

    for (OrthogonalView *view : {m_axialView, m_sagittalView, m_coronalView})
    {
        view->setFocusPolicy(Qt::StrongFocus);
        view->installEventFilter(this);
    }
    // The slice keys reach routeSliceKey() before the focused widget: a spin box, list or combo
    // box would otherwise take the letter, and the 3D view would read W, S, A as VTK's own keys.
    qApp->installEventFilter(this);

    // Keep minimums modest so OS tiling/snap (Win+arrow) can fit on half-screen
    // without spilling into adjacent monitors.
    m_axialView->setMinimumSize(120, 120);
    m_sagittalView->setMinimumSize(120, 120);
    m_coronalView->setMinimumSize(120, 120);
    m_mask3DView->setMinimumSize(120, 120);

    // Overlay toggles float on the image itself, so they carry their own scrim
    // instead of a panel: the CT underneath is the material here.
    const QString toggleCheckStyle =
        QString("QCheckBox { background-color: rgba(20, 19, 18, 0.72); color: %1; "
                "padding: 3px 8px; border-radius: %2px; }")
            .arg(Theme::kInk)
            .arg(Theme::kRadiusCap);
    auto createToggleCheck = [&toggleCheckStyle](const QString &text, const QString &tooltip, bool checked) -> QCheckBox *
    {
        QCheckBox *check = new QCheckBox(text);
        check->setToolTip(tooltip);
        check->setChecked(checked);
        check->setStyleSheet(toggleCheckStyle);
        return check;
    };

    QCheckBox *axialMaskCheck = nullptr;
    QCheckBox *axialSeedsCheck = nullptr;
    QCheckBox *sagittalMaskCheck = nullptr;
    QCheckBox *sagittalSeedsCheck = nullptr;
    QCheckBox *coronalMaskCheck = nullptr;
    QCheckBox *coronalSeedsCheck = nullptr;

    auto createSlicePanel = [](const QString &title, OrthogonalView *view, QLabel *label, QSlider *slider,
                               QWidget **sliderRow = nullptr) -> QWidget *
    {
        QWidget *panel = new QWidget();
        QVBoxLayout *panelLayout = new QVBoxLayout(panel);
        panelLayout->setContentsMargins(0, 0, 0, 0);
        panelLayout->setSpacing(4);

        label->setText(title + ": 0/0");
        label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

        slider->setRange(0, 0);
        slider->setValue(0);
        slider->setSingleStep(1); // one slice per "-"/"+" click
        slider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        QWidget *row = makeSliderStepperRow(slider, panel);
        panelLayout->addWidget(view, 1);
        panelLayout->addWidget(label);
        panelLayout->addWidget(row);
        if (sliderRow)
            *sliderRow = row;
        return panel;
    };

    auto addSliceToggleRow = [&](QWidget *panel, const QString &viewName,
                                 bool maskEnabled, bool seedsEnabled,
                                 QCheckBox **maskOut, QCheckBox **seedsOut)
    {
        auto *panelLayout = qobject_cast<QVBoxLayout *>(panel->layout());
        if (!panelLayout)
            return;

        QWidget *toggleRow = new QWidget(panel);
        QHBoxLayout *toggleRowLayout = new QHBoxLayout(toggleRow);
        toggleRowLayout->setContentsMargins(0, 0, 0, 0);
        toggleRowLayout->setSpacing(6);
        toggleRowLayout->addStretch();

        QCheckBox *showMask = createToggleCheck("Show Mask", QString("Show mask overlay in %1 view").arg(viewName), maskEnabled);
        QCheckBox *showSeeds = createToggleCheck("Show Seeds", QString("Show seeds in %1 view").arg(viewName), seedsEnabled);

        toggleRowLayout->addWidget(showMask);
        toggleRowLayout->addWidget(showSeeds);
        toggleRowLayout->addWidget(makeSeedTypeFilterCombo());

        panelLayout->addWidget(toggleRow);
        if (maskOut)
            *maskOut = showMask;
        if (seedsOut)
            *seedsOut = showSeeds;
    };

    m_axialPanel = createSlicePanel("Axial", m_axialView, m_axialLabel, m_axialSlider, &m_axialSliderRow);
    m_axialPanel->setObjectName("axialPanel");
    m_axialLabel->setObjectName("axialTitle");
    m_sagittalPanel = createSlicePanel("Sagittal", m_sagittalView, m_sagittalLabel, m_sagittalSlider);
    m_sagittalPanel->setObjectName("sagittalPanel");
    m_coronalPanel = createSlicePanel("Coronal", m_coronalView, m_coronalLabel, m_coronalSlider);
    m_coronalPanel->setObjectName("coronalPanel");
    addSliceToggleRow(m_axialPanel, "axial", m_enableAxialMask, m_enableAxialSeeds,
                      &axialMaskCheck, &axialSeedsCheck);
    addSliceToggleRow(m_sagittalPanel, "sagittal", m_enableSagittalMask, m_enableSagittalSeeds,
                      &sagittalMaskCheck, &sagittalSeedsCheck);
    addSliceToggleRow(m_coronalPanel, "coronal", m_enableCoronalMask, m_enableCoronalSeeds,
                      &coronalMaskCheck, &coronalSeedsCheck);

    m_showMaskCheck = axialMaskCheck;

    // The 3D toggles used to float over the canvas, which put them on top of
    // the view's own status line. They now sit in flow under the canvas, in the
    // same place as the toggle rows of the three slice panels beside it.
    m_renderPanel = new QWidget();
    m_renderPanel->setObjectName("renderPanel");
    QVBoxLayout *renderPanelLayout = new QVBoxLayout(m_renderPanel);
    renderPanelLayout->setContentsMargins(0, 0, 0, 0);
    renderPanelLayout->setSpacing(4);
    renderPanelLayout->addWidget(m_mask3DView, 1);
    QWidget *renderTogglePanel = new QWidget(m_renderPanel);
    QHBoxLayout *renderToggleLayout = new QHBoxLayout(renderTogglePanel);
    renderToggleLayout->setContentsMargins(0, 0, 0, 0);
    renderToggleLayout->setSpacing(6);
    renderToggleLayout->addStretch();

    m_show3DCheck = new QCheckBox("Show 3D");
    m_show3DCheck->setToolTip("Enable 3D mask visualization");
    m_show3DCheck->setChecked(false);
    m_show3DCheck->setStyleSheet(toggleCheckStyle);
    renderToggleLayout->addWidget(m_show3DCheck);

    m_showSeedsCheck = createToggleCheck("Show Seeds", "Show seed points in 3D and slice views", true);
    renderToggleLayout->addWidget(m_showSeedsCheck);

    // Seed-type filter: restrict visible seeds to internal (object) or external (background) only.
    renderToggleLayout->addWidget(makeSeedTypeFilterCombo());

    renderPanelLayout->addWidget(renderTogglePanel);

    m_viewGrid->addWidget(m_axialPanel, 0, 0);
    m_viewGrid->addWidget(m_sagittalPanel, 0, 1);
    m_viewGrid->addWidget(m_coronalPanel, 1, 0);
    m_viewGrid->addWidget(m_renderPanel, 1, 1);
    m_viewGrid->setColumnStretch(0, 1);
    m_viewGrid->setColumnStretch(1, 1);
    m_viewGrid->setRowStretch(0, 1);
    m_viewGrid->setRowStretch(1, 1);
    m_viewGrid->setSpacing(6);

    QWidget *viewContainer = new QWidget();
    viewContainer->setObjectName("viewContainer");
    viewContainer->setLayout(m_viewGrid);
    viewContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    viewContainer->setMinimumWidth(0);
    contentSplitter->addWidget(viewContainer);

    // =====================================================
    // RIGHT SIDEBAR: File Management
    // =====================================================
    QWidget *sidebar = new QWidget();
    sidebar->setMinimumWidth(100);
    sidebar->setMaximumWidth(520);
    QVBoxLayout *sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setSpacing(4);
    sidebarLayout->setContentsMargins(4, 4, 4, 4);
    m_sidebarSplitter = new QSplitter(Qt::Vertical, sidebar);
    QSplitter *sidebarSplitter = m_sidebarSplitter;
    sidebarSplitter->setObjectName("sidebarSplitter");
    sidebarSplitter->setChildrenCollapsible(false);
    sidebarSplitter->setHandleWidth(6);
    sidebarSplitter->setToolTip("Drag handles to resize each right-side block.");

    // Label selector at top
    SectionGroup *labelGroup = new SectionGroup("Label");
    labelGroup->setMinimumHeight(90);
    QHBoxLayout *labelLayout = new QHBoxLayout(labelGroup);
    labelLayout->setSpacing(6);

    m_labelSelector = new QSpinBox();
    m_labelSelector->setObjectName("labelSelector");
    m_labelSelector->setRange(0, 255);
    m_labelSelector->setToolTip("Select label (0-255) for seeds and mask");
    labelLayout->addWidget(m_labelSelector);

    m_labelColorIndicator = new QLabel();
    m_labelColorIndicator->setFixedSize(24, 24);
    m_labelColorIndicator->setFrameStyle(QFrame::Box | QFrame::Plain);
    m_labelColorIndicator->setToolTip("Color for current label");
    updateLabelColor(0);
    labelLayout->addWidget(m_labelColorIndicator);

    connect(m_labelSelector, QOverload<int>::of(&QSpinBox::valueChanged), this, &ManualSeedSelector::updateLabelColor);

    m_activeLabelName = new QLabel();
    m_activeLabelName->setObjectName("activeLabelName");
    m_activeLabelName->setMinimumWidth(60);
    m_activeLabelName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    labelLayout->addWidget(m_activeLabelName, 1);
    connect(m_labelSelector, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int)
            { updateActiveLabelName(); });
    updateActiveLabelName(); // the table may have been restored before this row existed

    sidebarSplitter->addWidget(labelGroup);

    // Loaded images section
    SectionGroup *niftiListGroup = new SectionGroup("Images");
    niftiListGroup->setMinimumHeight(150);
    QVBoxLayout *niftiListLayout = new QVBoxLayout(niftiListGroup);
    niftiListLayout->setSpacing(4);

    m_niftiList = new QListWidget();
    m_niftiList->setObjectName("imageList");
    m_niftiList->setMinimumHeight(70);
    m_niftiList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_niftiList->setToolTip("Click to select which image to display");
    m_niftiList->viewport()->installEventFilter(this);
    niftiListLayout->addWidget(m_niftiList);

    QHBoxLayout *niftiButtonsLayout = new QHBoxLayout();
    niftiButtonsLayout->setContentsMargins(0, 3, 0, 0);
    niftiButtonsLayout->setSpacing(10);

    auto configureNiftiIconButton = [](QToolButton *button)
    {
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setAutoRaise(true);
        button->setFixedSize(20, 20);
        button->setIconSize(QSize(18, 18));
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(R"(
            QToolButton {
                background: transparent;
                border: none;
                padding: 0px;
            }
            QToolButton:hover {
                background: transparent;
                border: none;
            }
            QToolButton:pressed {
                background: transparent;
                border: none;
            }
            QToolButton:focus {
                outline: none;
                border: none;
            }
        )");
    };

    QToolButton *btnAddNifti = new QToolButton();
    btnAddNifti->setIcon(makeMonochromeIcon(kAddIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Add, QSize(16, 16))));
    btnAddNifti->setToolTip("Add");
    configureNiftiIconButton(btnAddNifti);
    connect(btnAddNifti, &QToolButton::clicked, this, &ManualSeedSelector::openImage);

    QToolButton *btnAddNiftiCsv = new QToolButton();
    btnAddNiftiCsv->setIcon(makeMonochromeIcon(kAddCsvIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::AddCsv, QSize(16, 16))));
    btnAddNiftiCsv->setToolTip("Add CSV");
    configureNiftiIconButton(btnAddNiftiCsv);
    connect(btnAddNiftiCsv, &QToolButton::clicked, this, &ManualSeedSelector::openImagesFromCsv);

    QToolButton *btnExportNiftiCsv = new QToolButton();
    btnExportNiftiCsv->setIcon(makeMonochromeIcon(kExportCsvIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::ExportCsv, QSize(16, 16))));
    btnExportNiftiCsv->setToolTip("Export CSV");
    configureNiftiIconButton(btnExportNiftiCsv);
    connect(btnExportNiftiCsv, &QToolButton::clicked, [this]()
            {
        if (m_images.empty()) {
            QMessageBox::information(this, "Export CSV", "There are no image paths to export.");
            return;
        }

        QString outputPath = QFileDialog::getSaveFileName(this, "Export Image Paths CSV", "", "CSV files (*.csv);;All files (*)");
        if (outputPath.isEmpty())
            return;
        if (!outputPath.toLower().endsWith(".csv"))
            outputPath += ".csv";

        QFile outputFile(outputPath);
        if (!outputFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QMessageBox::warning(this, "Export CSV", QString("Failed to save CSV:\n%1").arg(outputPath));
            return;
        }

        QTextStream stream(&outputFile);
        stream << "image_path\n";
        for (const ImageData &imageData : m_images)
            stream << csvEscapeCell(QString::fromStdString(imageData.imagePath)) << '\n';

        if (m_statusLabel)
            m_statusLabel->setText(QString("Exported %1 image path(s) to %2").arg(m_images.size()).arg(outputPath));
    });

    QToolButton *btnRemoveNifti = new QToolButton();
    btnRemoveNifti->setIcon(makeMonochromeIcon(kRemoveIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Remove, QSize(16, 16))));
    btnRemoveNifti->setToolTip("Remove");
    configureNiftiIconButton(btnRemoveNifti);
    connect(btnRemoveNifti, &QToolButton::clicked, [this]()
            {
        int currentRow = m_niftiList->currentRow();
        if (currentRow >= 0 && currentRow < static_cast<int>(m_images.size())) {
            if (currentRow == m_currentImageIndex) {
                MaskEditLoss loss;
                loss.everything = true;
                if (!confirmMaskEditLoss("Removing the image", loss))
                    return;
            }
            const QString removedName = QFileInfo(QString::fromStdString(m_images[currentRow].imagePath)).fileName();
            m_images.erase(m_images.begin() + currentRow);
            delete m_niftiList->takeItem(currentRow);
            renumberNiftiListItems();
            if (currentRow == m_currentImageIndex) {
                showNoImage();
            } else if (m_currentImageIndex > currentRow) {
                m_currentImageIndex--;
            }
            if (m_statusLabel)
                m_statusLabel->setText(QString("Removed image: %1").arg(removedName));
        } });

    QToolButton *btnRemoveAllNifti = new QToolButton();
    btnRemoveAllNifti->setIcon(makeMonochromeIcon(kRemoveAllIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::RemoveAll, QSize(16, 16))));
    btnRemoveAllNifti->setToolTip("Remove All");
    configureNiftiIconButton(btnRemoveAllNifti);
    connect(btnRemoveAllNifti, &QToolButton::clicked, [this]()
            {
        if (m_images.empty())
            return;

        QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            "Confirm Remove All",
            "Are you sure you want to remove all images from the list?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        MaskEditLoss loss;
        loss.everything = true;
        if (!confirmMaskEditLoss("Removing all images", loss))
            return;

        m_images.clear();
        m_niftiList->clear();
        showNoImage();
        if (m_statusLabel)
            m_statusLabel->setText("All images removed.");
    });

    niftiButtonsLayout->addStretch(1);
    niftiButtonsLayout->addWidget(btnAddNifti);
    niftiButtonsLayout->addWidget(btnAddNiftiCsv);
    niftiButtonsLayout->addWidget(btnExportNiftiCsv);
    niftiButtonsLayout->addWidget(btnRemoveNifti);
    niftiButtonsLayout->addWidget(btnRemoveAllNifti);
    niftiButtonsLayout->addStretch(1);
    niftiListLayout->addLayout(niftiButtonsLayout);

    m_autoDetectAssociationsCheck = new QCheckBox("Auto-detect masks/seeds");
    m_autoDetectAssociationsCheck->setChecked(m_autoDetectAssociatedFiles);
    m_autoDetectAssociationsCheck->setToolTip("Automatically scan image folder for associated masks (.nii/.nii.gz) and seeds (.txt)");
    connect(m_autoDetectAssociationsCheck, &QCheckBox::toggled, this, [this](bool enabled)
            {
        m_autoDetectAssociatedFiles = enabled;
        if (m_statusLabel)
        {
            m_statusLabel->setText(enabled
                                       ? "Auto-detection of masks/seeds enabled."
                                       : "Auto-detection of masks/seeds disabled.");
        } });
    niftiListLayout->addWidget(m_autoDetectAssociationsCheck);

    // Connect item selection to load the image
    connect(m_niftiList, &QListWidget::currentRowChanged, this, &ManualSeedSelector::selectImageRow);

    sidebarSplitter->addWidget(niftiListGroup);

    // Masks section
    SectionGroup *maskListGroup = new SectionGroup("Masks");
    maskListGroup->setMinimumHeight(140);
    QVBoxLayout *maskListLayout = new QVBoxLayout(maskListGroup);
    maskListLayout->setSpacing(4);

    m_maskList = new QListWidget();
    m_maskList->setObjectName("maskList");
    m_maskList->setMinimumHeight(70);
    m_maskList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_maskList->setToolTip("Click the eye to show a mask; every mask with an open eye is drawn.\n"
                           "Click a name only to choose which mask you edit.");
    // The eye lives in the row's left margin: the delegate paints it, and the
    // viewport filter turns a click there into a visibility toggle rather than
    // a selection.
    m_maskList->setItemDelegate(new MaskListDelegate(m_maskList));
    m_maskList->viewport()->installEventFilter(this);
    maskListLayout->addWidget(m_maskList);

    QHBoxLayout *maskButtonsLayout = new QHBoxLayout();
    maskButtonsLayout->setContentsMargins(0, 3, 0, 0);
    maskButtonsLayout->setSpacing(10);

    QToolButton *btnLoadMask = new QToolButton();
    btnLoadMask->setIcon(makeMonochromeIcon(kLoadIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Load, QSize(16, 16))));
    btnLoadMask->setToolTip("Add");
    configureNiftiIconButton(btnLoadMask);
    connect(btnLoadMask, &QToolButton::clicked, [this]()
            {
        const bool hadImage = hasImage();
        QStringList files = QFileDialog::getOpenFileNames(this, "Open Masks", "",
                                                          maskOpenFileFilter());
        if (files.isEmpty())
            return;

        int duplicateCount = 0;
        int missingCount = 0;
        const int added = addMaskPathsToCurrentContext(files, &duplicateCount, &missingCount);
        const QString targetLabel = (resolveMaskTargetImageIndex() >= 0) ? "current image" : "global mask list";
        if (m_statusLabel)
            m_statusLabel->setText(QString("Added %1 mask(s) to %2, %3 duplicate(s), %4 missing")
                                       .arg(added)
                                       .arg(targetLabel)
                                       .arg(duplicateCount)
                                       .arg(missingCount));

        if (!hadImage && added > 0)
        {
            for (const QString &candidate : files)
            {
                const QString abs = QFileInfo(candidate).absoluteFilePath();
                if (QFileInfo::exists(abs))
                {
                    // No image to look at: show the first mask straight away.
                    if (loadMaskFromFile(abs.toStdString()))
                        setActiveMaskVisible();
                    updateViews();
                    break;
                }
            }
        }
    });

    QToolButton *btnLoadMaskCsv = new QToolButton();
    btnLoadMaskCsv->setIcon(makeMonochromeIcon(kAddCsvIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::AddCsv, QSize(16, 16))));
    btnLoadMaskCsv->setToolTip("Add CSV");
    configureNiftiIconButton(btnLoadMaskCsv);
    connect(btnLoadMaskCsv, &QToolButton::clicked, this, &ManualSeedSelector::openMasksFromCsv);

    QToolButton *btnRefreshMasks = new QToolButton();
    btnRefreshMasks->setIcon(makeMonochromeIcon(kRefreshIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Refresh, QSize(16, 16))));
    btnRefreshMasks->setToolTip("Refresh masks and seeds for current image");
    configureNiftiIconButton(btnRefreshMasks);
    connect(btnRefreshMasks, &QToolButton::clicked, [this]()
            {
        refreshAssociatedFilesForCurrentImage(true);
        if (m_statusLabel)
            m_statusLabel->setText("Refreshed masks and seeds for current image.");
    });

    QToolButton *btnRemoveMask = new QToolButton();
    btnRemoveMask->setIcon(makeMonochromeIcon(kRemoveIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Remove, QSize(16, 16))));
    btnRemoveMask->setToolTip("Remove selected mask");
    configureNiftiIconButton(btnRemoveMask);
    connect(btnRemoveMask, &QToolButton::clicked, [this]()
            {
        if (!m_maskList || !m_maskList->currentItem()) {
            QMessageBox::information(this, "Remove Mask", "Please select a mask in the list.");
            return;
        }

        QListWidgetItem *item = m_maskList->currentItem();
        const QString path = QDir::cleanPath(QFileInfo(item->data(kPathRole).toString()).absoluteFilePath());
        const QString activeMaskPath = QDir::cleanPath(QFileInfo(QString::fromStdString(m_loadedMaskPath)).absoluteFilePath());
        const bool removingActiveMask = (!activeMaskPath.isEmpty() && path == activeMaskPath);
        MaskEditLoss loss;
        loss.path = path;
        if (!confirmMaskEditLoss(QString("Removing %1").arg(QFileInfo(path).fileName()), loss))
            return;
        if (!forgetMaskPath(path, item->data(kMaskSourceImageRole).toInt())) {
            QMessageBox::warning(this, "Remove Mask", "Selected mask is not present in the internal list.");
            return;
        }
        updateViews();
        if (m_statusLabel)
            m_statusLabel->setText(removingActiveMask
                                       ? QString("Removed active mask: %1 (overlay cleared)").arg(path)
                                       : QString("Removed mask: %1").arg(path));
    });

    QToolButton *btnRemoveAllMasks = new QToolButton();
    btnRemoveAllMasks->setIcon(makeMonochromeIcon(kRemoveAllIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::RemoveAll, QSize(16, 16))));
    btnRemoveAllMasks->setToolTip("Remove all masks from current scope");
    configureNiftiIconButton(btnRemoveAllMasks);
    connect(btnRemoveAllMasks, &QToolButton::clicked, [this]()
            {
        if (!m_maskList || m_maskList->count() == 0)
            return;

        QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            "Confirm Remove All Masks",
            "Are you sure you want to remove all masks shown in the current list?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        MaskEditLoss loss;
        loss.everything = true;
        if (!confirmMaskEditLoss("Removing all masks", loss))
            return;

        std::vector<std::unordered_set<std::string>> perImageToRemove(m_images.size());
        std::unordered_set<std::string> globalToRemove;
        globalToRemove.reserve(static_cast<size_t>(m_maskList->count()));
        const QString activeMaskPath = QDir::cleanPath(QFileInfo(QString::fromStdString(m_loadedMaskPath)).absoluteFilePath());

        for (int i = 0; i < m_maskList->count(); ++i)
        {
            QListWidgetItem *item = m_maskList->item(i);
            if (!item)
                continue;

            const QString path = QDir::cleanPath(QFileInfo(item->data(kPathRole).toString()).absoluteFilePath());
            if (path.isEmpty())
                continue;

            const std::string key = path.toStdString();
            dropMaskLayer(path); // a removed row has no eye left to close
            const int sourceImageIndex = item->data(kMaskSourceImageRole).toInt();
            if (sourceImageIndex >= 0 && sourceImageIndex < static_cast<int>(m_images.size()))
                perImageToRemove[static_cast<size_t>(sourceImageIndex)].insert(key);
            else
                globalToRemove.insert(key);
        }

        bool removedActiveMask = false;
        if (!activeMaskPath.isEmpty())
        {
            const std::string activeKey = activeMaskPath.toStdString();
            if (globalToRemove.find(activeKey) != globalToRemove.end())
                removedActiveMask = true;
            if (!removedActiveMask)
            {
                for (const auto &toRemove : perImageToRemove)
                {
                    if (toRemove.find(activeKey) != toRemove.end())
                    {
                        removedActiveMask = true;
                        break;
                    }
                }
            }
        }

        int removedCount = 0;
        for (size_t imageIdx = 0; imageIdx < m_images.size(); ++imageIdx)
        {
            const auto &toRemove = perImageToRemove[imageIdx];
            if (toRemove.empty())
                continue;

            auto &paths = m_images[imageIdx].maskPaths;
            const auto oldSize = paths.size();
            paths.erase(std::remove_if(paths.begin(), paths.end(), [&toRemove](const std::string &p)
                                       { return toRemove.find(p) != toRemove.end(); }),
                        paths.end());
            removedCount += static_cast<int>(oldSize - paths.size());
        }

        if (!globalToRemove.empty())
        {
            const auto oldSize = m_unassignedMaskPaths.size();
            m_unassignedMaskPaths.erase(
                std::remove_if(m_unassignedMaskPaths.begin(), m_unassignedMaskPaths.end(), [&globalToRemove](const std::string &p)
                               { return globalToRemove.find(p) != globalToRemove.end(); }),
                m_unassignedMaskPaths.end());
            removedCount += static_cast<int>(oldSize - m_unassignedMaskPaths.size());
        }

        if (removedActiveMask)
        {
            m_loadedMaskPath.clear();
            m_pendingActiveMaskPath.clear();
            m_maskData.clear();
            m_maskHistory.reset(true);
            m_maskDimX = 0;
            m_maskDimY = 0;
            m_maskDimZ = 0;
        }

        m_mask3DDirty = true;
        updateMaskSeedLists();
        updateViews();
        if (m_statusLabel)
            m_statusLabel->setText(removedActiveMask
                                       ? QString("Removed %1 mask(s) from current list scope (active overlay cleared).").arg(removedCount)
                                       : QString("Removed %1 mask(s) from current list scope.").arg(removedCount));
    });

    maskButtonsLayout->addStretch(1);
    maskButtonsLayout->addWidget(btnLoadMask);
    maskButtonsLayout->addWidget(btnLoadMaskCsv);
    maskButtonsLayout->addWidget(btnRefreshMasks);
    maskButtonsLayout->addWidget(btnRemoveMask);
    maskButtonsLayout->addWidget(btnRemoveAllMasks);
    maskButtonsLayout->addStretch(1);
    maskListLayout->addLayout(maskButtonsLayout);

    // Selecting a row picks which mask is editable. It does not put it on
    // screen — the eye does that — and it does not read the file either: the
    // voxels are fetched by the first operation that needs them, so clicking
    // down a list of masks costs nothing.
    connect(m_maskList, &QListWidget::itemClicked, [this](QListWidgetItem *item)
            {
        if (!item)
            return;

        const QString maskPath = QFileInfo(item->data(kPathRole).toString()).absoluteFilePath();
        if (maskPath.isEmpty()) {
            QMessageBox::warning(this, "Load Mask", "Selected mask item has no valid path.");
            return;
        }

        if (!selectActiveMask(maskPath)) {
            updateMaskSeedLists(); // the row goes back to the mask still edited
            return;
        }

        // Read the row before refreshing the list: that rebuild deletes every
        // item, this one included.
        const QString name = displayNameForPath(maskPath, QFileInfo(maskPath).fileName());
        const MaskLayer *layer = findMaskLayer(maskPath);
        const bool shown = (layer && layer->visible);

        updateMaskSeedLists();
        updateViews();
        if (m_statusLabel)
        {
            m_statusLabel->setText(shown
                                       ? QString("Editing mask: %1").arg(name)
                                       : QString("Editing mask: %1 (click its eye to show it)").arg(name));
        }
    });

    sidebarSplitter->addWidget(maskListGroup);

    // Seed Groups section
    SectionGroup *seedListGroup = new SectionGroup("Seed Groups");
    seedListGroup->setMinimumHeight(140);
    QVBoxLayout *seedListLayout = new QVBoxLayout(seedListGroup);
    seedListLayout->setSpacing(4);

    m_seedList = new QListWidget();
    m_seedList->setObjectName("seedList");
    m_seedList->setMinimumHeight(70);
    m_seedList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_seedList->setToolTip("Click to load seeds - Colors indicate which image they belong to");
    seedListLayout->addWidget(m_seedList);

    QHBoxLayout *seedButtonsLayout = new QHBoxLayout();
    seedButtonsLayout->setContentsMargins(0, 3, 0, 0);
    seedButtonsLayout->setSpacing(10);

    QToolButton *btnLoadSeeds = new QToolButton();
    btnLoadSeeds->setIcon(makeMonochromeIcon(kLoadIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Load, QSize(16, 16))));
    btnLoadSeeds->setToolTip("Load seeds for current image");
    configureNiftiIconButton(btnLoadSeeds);
    connect(btnLoadSeeds, &QToolButton::clicked, [this]()
            {
        if (m_currentImageIndex < 0) {
            QMessageBox::warning(this, "Load Seeds", "Please select an image first.");
            return;
        }
        QStringList files = QFileDialog::getOpenFileNames(this, "Open Seeds", "", "Text files (*.txt)");
        for (const QString &f : files) {
            std::string path = f.toStdString();
            m_images[m_currentImageIndex].seedPaths.push_back(path);
        }
        updateMaskSeedLists();
        if (m_statusLabel)
            m_statusLabel->setText(QString("Added %1 seed group(s) to current image.").arg(files.size())); });

    QToolButton *btnRefreshSeeds = new QToolButton();
    btnRefreshSeeds->setIcon(makeMonochromeIcon(kRefreshIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Refresh, QSize(16, 16))));
    btnRefreshSeeds->setToolTip("Refresh masks and seeds for current image");
    configureNiftiIconButton(btnRefreshSeeds);
    connect(btnRefreshSeeds, &QToolButton::clicked, [this]()
            {
        refreshAssociatedFilesForCurrentImage(true);
        if (m_statusLabel)
            m_statusLabel->setText("Refreshed masks and seeds for current image.");
    });

    QToolButton *btnRemoveSeed = new QToolButton();
    btnRemoveSeed->setIcon(makeMonochromeIcon(kRemoveIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::Remove, QSize(16, 16))));
    btnRemoveSeed->setToolTip("Remove selected seed group");
    configureNiftiIconButton(btnRemoveSeed);
    connect(btnRemoveSeed, &QToolButton::clicked, [this]()
            {
        if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size())) {
            QMessageBox::warning(this, "Remove Seed Group", "Please select an image first.");
            return;
        }

        const int row = m_seedList ? m_seedList->currentRow() : -1;
        auto &seedPaths = m_images[m_currentImageIndex].seedPaths;
        if (row < 0 || row >= static_cast<int>(seedPaths.size())) {
            QMessageBox::information(this, "Remove Seed Group", "Please select a seed group in the list.");
            return;
        }

        const QString removedPath = QFileInfo(QString::fromStdString(seedPaths[static_cast<size_t>(row)])).absoluteFilePath();
        seedPaths.erase(seedPaths.begin() + row);
        const bool clearedSeeds = dropSeedsFromFile(removedPath);
        updateMaskSeedLists();
        if (m_seedList && m_seedList->count() > 0)
            m_seedList->setCurrentRow(std::min(row, m_seedList->count() - 1));
        if (clearedSeeds)
            updateViews();
        if (m_statusLabel)
            m_statusLabel->setText(clearedSeeds
                                       ? QString("Removed seed group: %1 (its seeds cleared)").arg(removedPath)
                                       : QString("Removed seed group: %1").arg(removedPath));
    });

    QToolButton *btnRemoveAllSeeds = new QToolButton();
    btnRemoveAllSeeds->setIcon(makeMonochromeIcon(kRemoveAllIconSvg, QSize(16, 16), makeFallbackButtonIcon(NiftiButtonIcon::RemoveAll, QSize(16, 16))));
    btnRemoveAllSeeds->setToolTip("Remove all seed groups for current image");
    configureNiftiIconButton(btnRemoveAllSeeds);
    connect(btnRemoveAllSeeds, &QToolButton::clicked, [this]()
            {
        if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size()))
            return;

        auto &seedPaths = m_images[m_currentImageIndex].seedPaths;
        if (seedPaths.empty())
            return;

        QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            "Confirm Remove All Seed Groups",
            "Are you sure you want to remove all seed groups from the current image?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;

        const int removedCount = static_cast<int>(seedPaths.size());
        bool clearedSeeds = false;
        for (const std::string &seedPath : seedPaths)
            clearedSeeds = dropSeedsFromFile(QString::fromStdString(seedPath)) || clearedSeeds;
        seedPaths.clear();
        updateMaskSeedLists();
        if (clearedSeeds)
            updateViews();
        if (m_statusLabel)
            m_statusLabel->setText(clearedSeeds
                                       ? QString("Removed %1 seed group(s) from current image (loaded seeds cleared).").arg(removedCount)
                                       : QString("Removed %1 seed group(s) from current image.").arg(removedCount));
    });

    seedButtonsLayout->addStretch(1);
    seedButtonsLayout->addWidget(btnLoadSeeds);
    seedButtonsLayout->addWidget(btnRefreshSeeds);
    seedButtonsLayout->addWidget(btnRemoveSeed);
    seedButtonsLayout->addWidget(btnRemoveAllSeeds);
    seedButtonsLayout->addStretch(1);
    seedListLayout->addLayout(seedButtonsLayout);

    // Connect item selection to load the seeds
    connect(m_seedList, &QListWidget::itemClicked, [this](QListWidgetItem *item)
            {
        if (!item || m_currentImageIndex < 0)
            return;

        const QString seedPath = QFileInfo(item->data(Qt::UserRole).toString()).absoluteFilePath();
        if (seedPath.isEmpty())
            return;

        if (loadSeedsFromFile(seedPath.toStdString()))
        {
            updateViews();
            if (m_statusLabel)
                m_statusLabel->setText(QString("Loaded seeds: %1").arg(QFileInfo(seedPath).fileName()));
        } });

    auto handlePathContextAction = [this](QListWidget *list, QListWidgetItem *item, const QString &resolvedPath, const QPoint &globalPos)
    {
        const QString cleanPath = QDir::cleanPath(QFileInfo(resolvedPath.trimmed()).absoluteFilePath());
        if (cleanPath.isEmpty())
            return;

        QMenu menu(this);
        MaskMenuActions maskActions;
        if (list == m_maskList)
            maskActions = appendMaskLayerMenuActions(menu, cleanPath);
        QAction *renameAction = menu.addAction("Rename\tF12");
        menu.addSeparator();
        QAction *copyPathAction = menu.addAction("Copy Path");
        QAction *revealPathAction = menu.addAction("Reveal File in Explorer");
        QAction *selectedAction = menu.exec(globalPos);
        if (!selectedAction)
            return;

        if (list == m_maskList && applyMaskLayerMenuAction(maskActions, selectedAction, cleanPath))
            return;

        if (selectedAction == renameAction)
        {
            promptRenameListItem(list, item);
            return;
        }

        if (selectedAction == copyPathAction)
        {
            QApplication::clipboard()->setText(cleanPath);
            if (m_statusLabel)
                m_statusLabel->setText(QString("Copied path: %1").arg(cleanPath));
            return;
        }

        if (selectedAction == revealPathAction)
        {
            QString openedPath;
            QString errorMessage;
            if (revealPathInFileManager(cleanPath, &openedPath, &errorMessage))
            {
                if (m_statusLabel)
                {
                    const QString shownPath = openedPath.isEmpty() ? cleanPath : openedPath;
                    m_statusLabel->setText(QString("Opened in file explorer: %1").arg(shownPath));
                }
            }
            else
            {
                QMessageBox::warning(this,
                                     "Reveal File in Explorer",
                                     errorMessage.isEmpty()
                                         ? QString("Failed to open the file explorer for:\n%1").arg(cleanPath)
                                         : QString("%1\n\nPath:\n%2").arg(errorMessage, cleanPath));
            }
        }
    };

    auto installPathContextMenu = [this, handlePathContextAction](QListWidget *listWidget, auto resolvePath)
    {
        if (!listWidget)
            return;
        listWidget->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(listWidget, &QListWidget::customContextMenuRequested, this, [listWidget, resolvePath, handlePathContextAction](const QPoint &pos)
                {
            QListWidgetItem *item = listWidget->itemAt(pos);
            if (!item)
                return;

            const QString resolvedPath = resolvePath(item).trimmed();
            if (resolvedPath.isEmpty())
                return;

            handlePathContextAction(listWidget, item, resolvedPath, listWidget->viewport()->mapToGlobal(pos));
        });
    };

    installPathContextMenu(m_maskList, [this](QListWidgetItem *item) -> QString
                           {
        if (!item)
            return {};
        QString path = item->data(Qt::UserRole).toString().trimmed();
        if (!path.isEmpty())
            return QFileInfo(path).absoluteFilePath();

        if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size()) || !m_maskList)
            return {};
        const int row = m_maskList->row(item);
        if (row < 0 || row >= static_cast<int>(m_images[m_currentImageIndex].maskPaths.size()))
            return {};
        return QFileInfo(QString::fromStdString(m_images[m_currentImageIndex].maskPaths[static_cast<size_t>(row)])).absoluteFilePath(); });

    installPathContextMenu(m_seedList, [this](QListWidgetItem *item) -> QString
                           {
        if (!item)
            return {};
        QString path = item->data(Qt::UserRole).toString().trimmed();
        if (!path.isEmpty())
            return QFileInfo(path).absoluteFilePath();

        if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size()) || !m_seedList)
            return {};
        const int row = m_seedList->row(item);
        if (row < 0 || row >= static_cast<int>(m_images[m_currentImageIndex].seedPaths.size()))
            return {};
        return QFileInfo(QString::fromStdString(m_images[m_currentImageIndex].seedPaths[static_cast<size_t>(row)])).absoluteFilePath(); });

    installPathContextMenu(m_niftiList, [](QListWidgetItem *item) -> QString
                           {
        if (!item)
            return {};
        return QFileInfo(item->data(kPathRole).toString().trimmed()).absoluteFilePath(); });

    // F12 renames the selected item in whichever file list currently has focus.
    QShortcut *renameShortcut = new QShortcut(QKeySequence(Qt::Key_F12), this);
    connect(renameShortcut, &QShortcut::activated, this, [this]()
            {
        for (QListWidget *list : {m_niftiList, m_maskList, m_seedList})
        {
            if (list && (list->hasFocus() || (list->viewport() && list->viewport()->hasFocus())))
            {
                promptRenameListItem(list, list->currentItem());
                return;
            }
        } });

    sidebarSplitter->addWidget(seedListGroup);
    sidebarSplitter->setStretchFactor(0, 0);
    sidebarSplitter->setStretchFactor(1, 1);
    sidebarSplitter->setStretchFactor(2, 1);
    sidebarSplitter->setStretchFactor(3, 1);
    sidebarSplitter->setSizes({100, 300, 220, 220});
    sidebarLayout->addWidget(sidebarSplitter, 1);

    contentSplitter->addWidget(sidebar);
    contentSplitter->setStretchFactor(0, 0); // tool sidebar: fixed-ish
    contentSplitter->setStretchFactor(1, 1); // view grid: expands
    contentSplitter->setStretchFactor(2, 0); // data sidebar: fixed-ish
    contentSplitter->setSizes({300, 780, 300});

    // =====================================================
    // BOTTOM: Logs + status bar (resizable via the main vertical splitter)
    // =====================================================
    QWidget *bottomPanel = new QWidget();
    bottomPanel->setObjectName("bottomPanel");
    QVBoxLayout *bottomSectionLayout = new QVBoxLayout(bottomPanel);
    bottomSectionLayout->setContentsMargins(0, 0, 0, 0);
    bottomSectionLayout->setSpacing(6);

    QLabel *logHeader = new QLabel("Logs");
    Theme::applyLabelStyle(logHeader);
    bottomSectionLayout->addWidget(logHeader, 0);

    m_logConsole = new QPlainTextEdit();
    m_logConsole->setObjectName("logConsole");
    m_logConsole->setReadOnly(true);
    m_logConsole->setMinimumHeight(60);
    m_logConsole->setFrameShape(QFrame::NoFrame);
    m_logConsole->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_logConsole->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_logConsole->setPlaceholderText("Background segmentation logs will appear here.");
    m_logConsole->document()->setMaximumBlockCount(500);
    bottomSectionLayout->addWidget(m_logConsole, 1);

    QHBoxLayout *bottomStatusLayout = new QHBoxLayout();
    bottomStatusLayout->setContentsMargins(0, 0, 0, 0);
    bottomStatusLayout->setSpacing(8);

    m_statusLabel = new QLabel("Ready - Load an image to begin");
    m_statusLabel->setObjectName("statusLabel");
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_statusLabel->setMinimumWidth(0);
    m_statusLabel->setWordWrap(false);
    bottomStatusLayout->addWidget(m_statusLabel, 1);

    m_segmentationProgressBar = new QProgressBar();
    m_segmentationProgressBar->setObjectName("progressBar");
    m_segmentationProgressBar->setRange(0, 0);
    m_segmentationProgressBar->setValue(0);
    m_segmentationProgressBar->setFormat("Segmentation running...");
    m_segmentationProgressBar->setTextVisible(true);
    m_segmentationProgressBar->setVisible(false);
    m_segmentationProgressBar->setMinimumWidth(240);
    bottomStatusLayout->addWidget(m_segmentationProgressBar, 0);

    // Busy indicator for a background image read.
    m_imageLoadProgressBar = new QProgressBar();
    m_imageLoadProgressBar->setObjectName("imageLoadProgressBar");
    m_imageLoadProgressBar->setRange(0, 0);
    m_imageLoadProgressBar->setTextVisible(true);
    m_imageLoadProgressBar->setVisible(false);
    m_imageLoadProgressBar->setMinimumWidth(240);
    bottomStatusLayout->addWidget(m_imageLoadProgressBar, 0);

    bottomSectionLayout->addLayout(bottomStatusLayout);

    // Main vertical splitter: work area (tools + views + data) above, logs below.
    m_mainSplitter = new QSplitter(Qt::Vertical);
    m_mainSplitter->setObjectName("mainSplitter");
    m_mainSplitter->setChildrenCollapsible(false);
    m_mainSplitter->setHandleWidth(6);
    m_mainSplitter->addWidget(contentSplitter);
    m_mainSplitter->addWidget(bottomPanel);
    m_mainSplitter->setStretchFactor(0, 1);
    m_mainSplitter->setStretchFactor(1, 0);
    m_mainSplitter->setSizes({760, 150});
    mainLayout->addWidget(m_mainSplitter, 1);

    m_viewUpdateTimer = new QTimer(this);
    m_viewUpdateTimer->setSingleShot(true);
    m_viewUpdateTimer->setInterval(kViewUpdateIntervalMs);
    connect(m_viewUpdateTimer, &QTimer::timeout, this, [this]()
            {
        if (m_pendingPlanes == 0)
            return;
        // Input is still arriving: draw what accumulated and hold for one more interval.
        m_viewUpdateTimer->start();
        updateViews(std::exchange(m_pendingPlanes, 0u)); });

    // =====================================================
    // SIGNAL CONNECTIONS
    // =====================================================

    // A slice slider recomposes its own view, through the hold timer; the other two
    // only when they have a 3D locate marker to drop, since any move drops it.
    const auto onSliceChanged = [this](unsigned plane)
    {
        updateSliceLabels();
        const bool hadMarker = m_locatedPoint.valid;
        m_locatedPoint = LocatedPoint{};
        requestViewUpdate(false, hadMarker ? kAllPlanes : plane);
    };
    connect(m_axialSlider, &QSlider::valueChanged, this, [onSliceChanged]() { onSliceChanged(kAxialPlane); });
    connect(m_sagittalSlider, &QSlider::valueChanged, this, [onSliceChanged]() { onSliceChanged(kSagittalPlane); });
    connect(m_coronalSlider, &QSlider::valueChanged, this, [onSliceChanged]() { onSliceChanged(kCoronalPlane); });

    // Window/Level controls
    connect(m_windowSlider, &RangeSlider::rangeChanged, [this](int low, int high)
            {
        if (m_blockWindowSignals) return;
        const float lo = sliderTickToWindowValue(low, m_windowGlobalMin, m_windowGlobalMax);
        const float hi = sliderTickToWindowValue(high, m_windowGlobalMin, m_windowGlobalMax);
        applyWindowFromValues(lo, hi, true); });

    connect(m_windowLevelSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [this](double level)
            {
        if (m_blockWindowSignals) return;
        double width = m_windowWidthSpin->value();
        float lo = static_cast<float>(level - width / 2.0);
        float hi = static_cast<float>(level + width / 2.0);
        applyWindowFromValues(lo, hi, false); });

    connect(m_windowWidthSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [this](double width)
            {
        if (m_blockWindowSignals) return;
        double level = m_windowLevelSpin->value();
        float lo = static_cast<float>(level - width / 2.0);
        float hi = static_cast<float>(level + width / 2.0);
        applyWindowFromValues(lo, hi, false); });

    connect(m_show3DCheck, &QCheckBox::toggled, [this](bool checked)
            {
        m_enable3DView = checked;
        if (m_mask3DView)
            m_mask3DView->setMaskVisible(m_enable3DView);
        if (checked && m_mask3DDirty && !isPlanarImage())
        {
            update3DMaskView();
            m_mask3DDirty = false;
        }
        updateViews(); });

    if (axialMaskCheck)
    {
        connect(axialMaskCheck, &QCheckBox::toggled, this, [this](bool checked)
                {
            m_enableAxialMask = checked;
            updateViews(); });
    }
    if (sagittalMaskCheck)
    {
        connect(sagittalMaskCheck, &QCheckBox::toggled, this, [this](bool checked)
                {
            m_enableSagittalMask = checked;
            updateViews(); });
    }
    if (coronalMaskCheck)
    {
        connect(coronalMaskCheck, &QCheckBox::toggled, this, [this](bool checked)
                {
            m_enableCoronalMask = checked;
            updateViews(); });
    }

    if (axialSeedsCheck)
    {
        connect(axialSeedsCheck, &QCheckBox::toggled, this, [this](bool checked)
                {
            m_enableAxialSeeds = checked;
            updateViews(); });
    }
    if (sagittalSeedsCheck)
    {
        connect(sagittalSeedsCheck, &QCheckBox::toggled, this, [this](bool checked)
                {
            m_enableSagittalSeeds = checked;
            updateViews(); });
    }
    if (coronalSeedsCheck)
    {
        connect(coronalSeedsCheck, &QCheckBox::toggled, this, [this](bool checked)
                {
            m_enableCoronalSeeds = checked;
            updateViews(); });
    }

    connect(m_showSeedsCheck, &QCheckBox::toggled, this, [this](bool checked)
            {
        m_enable3DSeeds = checked;
        if (m_mask3DView)
            m_mask3DView->setSeedsVisible(m_enable3DSeeds);
        updateViews(); });

    connect(m_axialView, &OrthogonalView::contextMenuRequested, this, [this](int x, int y, const QPoint &globalPos)
            { showViewContextMenu(SlicePlane::Axial, x, y, globalPos); });
    connect(m_sagittalView, &OrthogonalView::contextMenuRequested, this, [this](int x, int y, const QPoint &globalPos)
            { showViewContextMenu(SlicePlane::Sagittal, x, y, globalPos); });
    connect(m_coronalView, &OrthogonalView::contextMenuRequested, this, [this](int x, int y, const QPoint &globalPos)
            { showViewContextMenu(SlicePlane::Coronal, x, y, globalPos); });

    // Mouse events for views
    connect(m_axialView, &OrthogonalView::mousePressed, this, [this](int x, int y, Qt::MouseButton b)
            {
        if (b == Qt::LeftButton && (QApplication::keyboardModifiers() & Qt::ControlModifier))
        {
            pickActiveLabelAt(x, y, m_axialSlider->value()); // Ctrl+click: paint with the label under the cursor
            return;
        }
        if (handleRulerMousePress(SlicePlane::Axial, x, y, b))
            return;
        if (isMaskTabActive() && m_maskMode != 0 && b == Qt::LeftButton)
        {
            commitMaskEdit(); // a press always starts a new stroke
            paintAxialMask(x, y);
        }
        else if (!isSeedsTabActive() && !isMaskTabActive() && b == Qt::LeftButton)
            beginSliceDrag(m_axialSliceDrag, y, m_axialSlider);
        else
            onAxialClicked(x, y, b); });
    connect(m_axialView, &OrthogonalView::mouseMoved, this, [this](int x, int y, Qt::MouseButtons buttons)
            {
        updateHoverStatus(SlicePlane::Axial, x, y, m_axialSlider->value());
        m_brushHover = BrushStamp{SlicePlane::Axial, x, y};
        if (isMaskTabActive() && m_maskMode != 0)
            m_axialView->update(); // the brush outline follows the pointer
        if (handleRulerMouseMove(SlicePlane::Axial, x, y, buttons))
            return;
        if (isMaskTabActive() && (buttons & Qt::LeftButton) && m_maskMode != 0)
            paintAxialMask(x, y);
        else if (isSeedsTabActive() && (buttons & Qt::LeftButton) && m_seedMode == 1)
            addSeed(x, y, m_axialSlider->value());
        else if (isSeedsTabActive() && (buttons & Qt::LeftButton) && m_seedMode == 2)
            eraseNear(x, y, m_axialSlider->value(), m_seedBrushRadius);
        else if (!isSeedsTabActive() && !isMaskTabActive() && (buttons & Qt::LeftButton))
            updateSliceDrag(m_axialSliceDrag, y, static_cast<int>(m_image.getSizeY()), m_axialSlider);
        else
            endSliceDrag(m_axialSliceDrag); });
    connect(m_axialView, &OrthogonalView::mouseReleased, this, [this](int x, int y, Qt::MouseButton b)
            {
        commitMaskEdit();
        if (handleRulerMouseRelease(SlicePlane::Axial, x, y, b))
        {
            requestViewUpdate(true);
            return;
        }
        endSliceDrag(m_axialSliceDrag);
        requestViewUpdate(true); });

    connect(m_sagittalView, &OrthogonalView::mousePressed, this, [this](int x, int y, Qt::MouseButton b)
            {
        if (b == Qt::LeftButton && (QApplication::keyboardModifiers() & Qt::ControlModifier))
        {
            pickActiveLabelAt(m_sagittalSlider->value(), x, y); // Ctrl+click: paint with the label under the cursor
            return;
        }
        if (handleRulerMousePress(SlicePlane::Sagittal, x, y, b))
            return;
        if (isMaskTabActive() && m_maskMode != 0 && b == Qt::LeftButton)
        {
            commitMaskEdit(); // a press always starts a new stroke
            paintSagittalMask(x, y);
        }
        else if (!isSeedsTabActive() && !isMaskTabActive() && b == Qt::LeftButton)
            beginSliceDrag(m_sagittalSliceDrag, y, m_sagittalSlider);
        else
            onSagittalClicked(x, y, b); });
    connect(m_sagittalView, &OrthogonalView::mouseMoved, this, [this](int x, int y, Qt::MouseButtons buttons)
            {
        updateHoverStatus(SlicePlane::Sagittal, m_sagittalSlider->value(), x, y);
        m_brushHover = BrushStamp{SlicePlane::Sagittal, x, y};
        if (isMaskTabActive() && m_maskMode != 0)
            m_sagittalView->update(); // the brush outline follows the pointer
        if (handleRulerMouseMove(SlicePlane::Sagittal, x, y, buttons))
            return;
        if (isMaskTabActive() && (buttons & Qt::LeftButton) && m_maskMode != 0)
            paintSagittalMask(x, y);
        else if (isSeedsTabActive() && (buttons & Qt::LeftButton) && m_seedMode == 1)
            addSeed(m_sagittalSlider->value(), x, y);
        else if (isSeedsTabActive() && (buttons & Qt::LeftButton) && m_seedMode == 2)
            eraseNear(m_sagittalSlider->value(), x, y, m_seedBrushRadius);
        else if (!isSeedsTabActive() && !isMaskTabActive() && (buttons & Qt::LeftButton))
            updateSliceDrag(m_sagittalSliceDrag, y, static_cast<int>(m_image.getSizeZ()), m_sagittalSlider);
        else
            endSliceDrag(m_sagittalSliceDrag); });
    connect(m_sagittalView, &OrthogonalView::mouseReleased, this, [this](int x, int y, Qt::MouseButton b)
            {
        commitMaskEdit();
        if (handleRulerMouseRelease(SlicePlane::Sagittal, x, y, b))
        {
            requestViewUpdate(true);
            return;
        }
        endSliceDrag(m_sagittalSliceDrag);
        requestViewUpdate(true); });

    connect(m_coronalView, &OrthogonalView::mousePressed, this, [this](int x, int y, Qt::MouseButton b)
            {
        if (b == Qt::LeftButton && (QApplication::keyboardModifiers() & Qt::ControlModifier))
        {
            pickActiveLabelAt(x, m_coronalSlider->value(), y); // Ctrl+click: paint with the label under the cursor
            return;
        }
        if (handleRulerMousePress(SlicePlane::Coronal, x, y, b))
            return;
        if (isMaskTabActive() && m_maskMode != 0 && b == Qt::LeftButton)
        {
            commitMaskEdit(); // a press always starts a new stroke
            paintCoronalMask(x, y);
        }
        else if (!isSeedsTabActive() && !isMaskTabActive() && b == Qt::LeftButton)
            beginSliceDrag(m_coronalSliceDrag, y, m_coronalSlider);
        else
            onCoronalClicked(x, y, b); });
    connect(m_coronalView, &OrthogonalView::mouseMoved, this, [this](int x, int y, Qt::MouseButtons buttons)
            {
        updateHoverStatus(SlicePlane::Coronal, x, m_coronalSlider->value(), y);
        m_brushHover = BrushStamp{SlicePlane::Coronal, x, y};
        if (isMaskTabActive() && m_maskMode != 0)
            m_coronalView->update(); // the brush outline follows the pointer
        if (handleRulerMouseMove(SlicePlane::Coronal, x, y, buttons))
            return;
        if (isMaskTabActive() && (buttons & Qt::LeftButton) && m_maskMode != 0)
            paintCoronalMask(x, y);
        else if (isSeedsTabActive() && (buttons & Qt::LeftButton) && m_seedMode == 1)
            addSeed(x, m_coronalSlider->value(), y);
        else if (isSeedsTabActive() && (buttons & Qt::LeftButton) && m_seedMode == 2)
            eraseNear(x, m_coronalSlider->value(), y, m_seedBrushRadius);
        else if (!isSeedsTabActive() && !isMaskTabActive() && (buttons & Qt::LeftButton))
            updateSliceDrag(m_coronalSliceDrag, y, static_cast<int>(m_image.getSizeZ()), m_coronalSlider);
        else
            endSliceDrag(m_coronalSliceDrag); });
    connect(m_coronalView, &OrthogonalView::mouseReleased, this, [this](int x, int y, Qt::MouseButton b)
            {
        commitMaskEdit();
        if (handleRulerMouseRelease(SlicePlane::Coronal, x, y, b))
        {
            requestViewUpdate(true);
            return;
        }
        endSliceDrag(m_coronalSliceDrag);
        requestViewUpdate(true); });

    // (Active-tool changes route through setActiveTool, which keeps the 3D
    // rectangle-erase state in sync; no tab-change handler is needed.)

    connect(m_mask3DView, &Mask3DView::eraseSeedsInRectangle, this, [this](const QVector<int> &seedIndices)
            {
        if (seedIndices.isEmpty() || m_seeds.empty())
            return;

        std::vector<char> removeMask(m_seeds.size(), 0);
        bool hasRemovals = false;
        for (int idx : seedIndices)
        {
            if (idx >= 0 && idx < static_cast<int>(m_seeds.size()) && !removeMask[static_cast<size_t>(idx)])
            {
                removeMask[static_cast<size_t>(idx)] = 1;
                hasRemovals = true;
            }
        }
        if (!hasRemovals)
            return;

        std::vector<Seed> kept;
        kept.reserve(m_seeds.size());
        for (size_t i = 0; i < m_seeds.size(); ++i)
        {
            if (!removeMask[i])
                kept.push_back(m_seeds[i]);
        }
        m_seeds.swap(kept);
        m_seedSliceIndex.invalidate();
        updateViews(); });

    // Shift+click on the 3D surface drives all three slice views to that voxel.
    connect(m_mask3DView, &Mask3DView::surfacePointPicked, this, [this](int x, int y, int z)
            {
        jumpToVoxel(x, y, z);
        // The surface is smoothed, so the picked voxel can sit just outside the vessel.
        if (const int node = solverNodeNear(x, y, z, 1.5, true); node >= 0)
            selectSolverNode(node, false);
        else if (const int segment = solverSegmentAtVoxel(x, y, z, 2))
            selectSolverSegment(segment - 1, false); });
    connect(m_mask3DView, &Mask3DView::labelRectangleSelected, this,
            [this](const ScreenRectangle &rectangle, RectangleErase scope)
            {
                if (scope == RectangleErase::ShownLabels)
                    eraseShownLabelsIn(rectangle);
                else
                    eraseActiveLabelIn(rectangle);
            });
    connect(m_mask3DView, &Mask3DView::surfacePointHovered, this, [this](int x, int y, int z)
            {
        if (!solverNetworkPlaced())
            return;
        const int node = solverNodeNear(x, y, z, 1.5, true);
        const int segment = node >= 0 ? 0 : solverSegmentAtVoxel(x, y, z, 2);
        setSolverHover(segment, node, x, y, z, -1);
        if (m_statusLabel)
        {
            QString text = QString("3D | x:%1 y:%2 z:%3").arg(x).arg(y).arg(z);
            if (node >= 0)
                text += QString(" | Node %1 (%2)").arg(node).arg(solverNodeKindName(solverNodeKind(m_solverNetwork, node)));
            else if (segment > 0)
                text += QString(" | Segment: %1").arg(m_solverNetwork.segments[static_cast<size_t>(segment - 1)].label);
            m_statusLabel->setText(text);
        } });
    connect(m_mask3DView, &Mask3DView::surfaceHoverLeft, this, [this]()
            {
        if (m_hoverSolverPlane < 0)
            setSolverHover(0, -1, 0, 0, 0, -1); });

    if (m_mask3DView)
        m_mask3DView->setSeedRectangleEraseEnabled(isSeedsTabActive() && m_seedMode == 2);

    // The wheel scrolls; it does not edit. Installed once every control exists.
    Theme::guardWheel(this);

    // Restore persisted window geometry, splitter sizes and section expansion.
    restoreUiState();
}

// =============================================================================
// IMAGE I/O
// =============================================================================

struct ManualSeedSelector::ImageLoadJob
{
    ImageData data; // a copy: the list may change while the file is read
    NiftiImage image;
    NpzImportReport report;
    std::string error;
    bool ok = false;
};

bool ManualSeedSelector::readImageData(const ImageData &data, NiftiImage &image, NpzImportReport &report,
                                       std::string &error)
{
    error.clear();
    bool ok = false;
    try
    {
        ok = data.isNumpy ? image.loadNumpy(data.imagePath, data.npzOptions, &report, &error)
                          : image.load(data.imagePath);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
    catch (...)
    {
        error = "unexpected error while reading";
        return false;
    }
    if (!ok && error.empty())
        error = image.lastError();
    return ok;
}

void ManualSeedSelector::setBackgroundImageLoading(bool enabled)
{
    m_backgroundImageLoading = enabled;
}

void ManualSeedSelector::waitForImageLoad()
{
    // A nested event loop quit by the completion, the same pattern the slice-run
    // tests use. Not processEvents(WaitForMoreEvents): a posted event can fail to
    // wake that on Windows, and it then blocks for good. The timer re-checks the
    // flag in case the signal fired before the loop was entered.
    while (m_imageLoad)
    {
        QEventLoop loop;
        QTimer poll;
        poll.setInterval(20);
        connect(&poll, &QTimer::timeout, &loop, [this, &loop]()
                {
            if (!m_imageLoad)
                loop.quit(); });
        connect(this, &ManualSeedSelector::imageLoadFinished, &loop, &QEventLoop::quit);
        poll.start();
        loop.exec();
    }
}

void ManualSeedSelector::setImageLoadIndicator(const QString &fileName)
{
    const bool loading = !fileName.isEmpty();
    const QString text = loading ? QString("Loading %1...").arg(fileName) : QString();
    if (m_imageLoadProgressBar)
    {
        m_imageLoadProgressBar->setFormat(text);
        m_imageLoadProgressBar->setVisible(loading);
    }
    if (m_statusLabel && loading)
        m_statusLabel->setText(text);
    if (loading)
        setCursor(Qt::BusyCursor);
    else
        unsetCursor();
}

void ManualSeedSelector::selectImageRow(int row)
{
    if (row < 0 || row >= static_cast<int>(m_images.size()))
        return;
    // A read in progress finishes first; its completion looks at the list's
    // current row and starts this one if it is still the one wanted.
    if (m_imageLoad)
        return;

    // Every mask of the current image goes with it.
    MaskEditLoss loss;
    loss.everything = true;
    if (!confirmMaskEditLoss(QString("Opening %1").arg(QFileInfo(QString::fromStdString(m_images[size_t(row)].imagePath)).fileName()),
                             loss))
    {
        if (m_niftiList)
        {
            QSignalBlocker blocker(m_niftiList);
            m_niftiList->setCurrentRow(m_currentImageIndex);
        }
        return;
    }

    // Persist current slice positions before switching images.
    if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
    {
        ImageData &current = m_images[static_cast<size_t>(m_currentImageIndex)];
        current.lastAxialSlice = m_axialSlider->value();
        current.lastSagittalSlice = m_sagittalSlider->value();
        current.lastCoronalSlice = m_coronalSlider->value();
    }

    if (m_backgroundImageLoading)
    {
        beginBackgroundImageLoad(row);
        return;
    }

    const ImageData &data = m_images[static_cast<size_t>(row)];
    NiftiImage image;
    NpzImportReport report;
    std::string error;
    if (readImageData(data, image, report, error))
        applyLoadedImage(row, std::move(image), data.isNumpy ? &report : nullptr);
    else
        reportImageLoadFailure(data.imagePath, error);
}

void ManualSeedSelector::beginBackgroundImageLoad(int row)
{
    auto job = std::make_shared<ImageLoadJob>();
    job->data = m_images[static_cast<size_t>(row)];
    m_imageLoad = job;
    setImageLoadIndicator(QFileInfo(QString::fromStdString(job->data.imagePath)).fileName());

    // The previous worker posted its result before exiting, so this returns at once.
    if (m_imageLoadWorker.joinable())
        m_imageLoadWorker.join();
    m_imageLoadWorker = std::thread([this, job]()
                                    {
        job->ok = readImageData(job->data, job->image, job->report, job->error);
        // Back to the GUI thread. Qt drops the call if the window is gone by then.
        QMetaObject::invokeMethod(this, [this, job]() { finishBackgroundImageLoad(job); }, Qt::QueuedConnection); });
}

void ManualSeedSelector::finishBackgroundImageLoad(const std::shared_ptr<ImageLoadJob> &job)
{
    if (m_imageLoad != job)
        return;
    m_imageLoad.reset();
    setImageLoadIndicator(QString());

    // The list may have changed while the file was read, so find the entry by path.
    const QString path = QString::fromStdString(job->data.imagePath);
    const int row = findImageIndexByPath(path);
    if (row < 0)
    {
        if (m_statusLabel)
            m_statusLabel->setText(QString("Discarded %1: it was removed from the list while loading.")
                                       .arg(QFileInfo(path).fileName()));
    }
    else if (!job->ok)
        reportImageLoadFailure(job->data.imagePath, job->error);
    else
    {
        // The previous image stayed editable while this one was read.
        MaskEditLoss loss;
        loss.everything = true;
        if (!confirmMaskEditLoss(QString("Opening %1").arg(QFileInfo(path).fileName()), loss))
        {
            if (m_niftiList)
            {
                QSignalBlocker blocker(m_niftiList);
                m_niftiList->setCurrentRow(m_currentImageIndex);
            }
            emit imageLoadFinished(false, path);
            return;
        }
        applyLoadedImage(row, std::move(job->image), job->data.isNumpy ? &job->report : nullptr);
    }
    emit imageLoadFinished(row >= 0 && job->ok, path);

    // The user may have selected another row meanwhile.
    const int wanted = m_niftiList ? m_niftiList->currentRow() : -1;
    if (wanted >= 0 && wanted != row && wanted < static_cast<int>(m_images.size()))
        selectImageRow(wanted);
}

void ManualSeedSelector::reportImageLoadFailure(const std::string &path, const std::string &reason)
{
    // Windows GUI builds keep no stderr, so the reason has to reach the window.
    const QString name = QFileInfo(QString::fromStdString(path)).fileName();
    const QString why = QString::fromStdString(reason);
    if (m_statusLabel)
        m_statusLabel->setText(why.isEmpty() ? QString("Could not read %1; see the log for details.").arg(name)
                                             : QString("Could not read %1: %2").arg(name, why));
    applySliceLayout();
}

void ManualSeedSelector::applyLoadedImage(int row, NiftiImage &&image, const NpzImportReport *numpyReport)
{
    ImageData &data = m_images[static_cast<size_t>(row)];
    if (numpyReport)
    {
        // Pin down whatever "Automatic" resolved to. Masks loaded next inherit it,
        // and reselecting the image later cannot silently resolve it differently.
        data.npzOptions.axisOrder = numpyReport->axisOrder;
        for (int i = 0; i < 3; ++i)
            data.npzOptions.flip[i] = numpyReport->flip[i];
    }
    const Mask3DView::CameraState preservedCamera =
        m_mask3DView ? m_mask3DView->captureCameraState() : Mask3DView::CameraState{};

    m_image = std::move(image);
    m_currentImageIndex = row;
    m_path = data.imagePath;
    // The file or its import options may have changed since the last export.
    m_nativeImagePath.clear();
    m_nativeImageSource.clear();
    autoDetectAssociatedFilesForImage(row, false);

    // Clear mask and seed data when switching images: masks drawn for the old
    // image sit on a grid the new one does not share.
    clearImageOverlays();
    m_maskSpacingX = m_image.getSpacingX();
    m_maskSpacingY = m_image.getSpacingY();
    m_maskSpacingZ = m_image.getSpacingZ();

    // Slider ranges, with their signals held: each change would otherwise
    // recompose all three views, and a value still ranged for the previous
    // image must not reach the new one. Restore the last position for this image.
    const int axialMax = std::max(0, static_cast<int>(m_image.getSizeZ()) - 1);
    const int sagittalMax = std::max(0, static_cast<int>(m_image.getSizeX()) - 1);
    const int coronalMax = std::max(0, static_cast<int>(m_image.getSizeY()) - 1);
    {
        const QSignalBlocker blockAxial(m_axialSlider);
        const QSignalBlocker blockSagittal(m_sagittalSlider);
        const QSignalBlocker blockCoronal(m_coronalSlider);
        m_axialSlider->setRange(0, axialMax);
        m_sagittalSlider->setRange(0, sagittalMax);
        m_coronalSlider->setRange(0, coronalMax);
        const int axialValue = data.lastAxialSlice < 0 ? axialMax / 2 : data.lastAxialSlice;
        const int sagittalValue = data.lastSagittalSlice < 0 ? sagittalMax / 2 : data.lastSagittalSlice;
        const int coronalValue = data.lastCoronalSlice < 0 ? coronalMax / 2 : data.lastCoronalSlice;
        m_axialSlider->setValue(std::clamp(axialValue, 0, axialMax));
        m_sagittalSlider->setValue(std::clamp(sagittalValue, 0, sagittalMax));
        m_coronalSlider->setValue(std::clamp(coronalValue, 0, coronalMax));
    }

    // Window/level setup; the spin boxes would otherwise recompose the views too.
    m_blockWindowSignals = true;
    configureWindowControls(m_image.getGlobalMin(), m_image.getGlobalMax(),
                            m_windowSlider,
                            m_windowLevelSpin,
                            m_windowWidthSpin,
                            &m_windowGlobalMin,
                            &m_windowGlobalMax,
                            &m_windowLow,
                            &m_windowHigh);
    m_blockWindowSignals = false;

    // Update mask and seed lists for this image, then draw it once.
    updateMaskSeedLists();
    applySliceLayout();
    updateViews();
    if (m_mask3DView && preservedCamera.valid)
        m_mask3DView->restoreCameraState(preservedCamera, true);
    if (m_statusLabel)
        m_statusLabel->setText(QString("Loaded: %1").arg(QString::fromStdString(m_path)));

    openAttachedFiles();

    // After the event loop has drawn the image, and only if it is still the open one.
    QTimer::singleShot(0, this, [this, path = m_path]()
                       {
        if (m_path == path)
            offerMaskAutosaves(); });
}

std::string ManualSeedSelector::nativeImagePath()
{
    const bool numpy = NiftiImage::isNumpyPath(m_path);
    if (m_path.empty() || !(numpy || NiftiImage::isRasterPath(m_path)))
        return m_path;

    // Reuse the export while the same image stays loaded.
    if (m_nativeImageSource == m_path && !m_nativeImagePath.empty() &&
        QFileInfo::exists(QString::fromStdString(m_nativeImagePath)))
        return m_nativeImagePath;

    if (!m_exportDir || !m_exportDir->isValid())
        m_exportDir = std::make_unique<QTemporaryDir>();
    const QString baseName = stripImageSuffix(QFileInfo(QString::fromStdString(m_path)).fileName());
    const QString prefix = numpy ? QStringLiteral("roift_npz_") : QStringLiteral("roift_src_");
    // A fresh subdirectory per export: a queued run may still be reading an earlier one,
    // and the file name stays roift_*_<base> because LUNAS names its case after it.
    QString exportPath;
    const QString subdir = QString::number(++m_exportCount);
    if (m_exportDir->isValid())
    {
        const QDir root(m_exportDir->path());
        if (root.mkpath(subdir))
            exportPath = QDir(root.filePath(subdir)).filePath(QString("%1%2.nii.gz").arg(prefix, baseName));
    }
    if (exportPath.isEmpty() || !m_image.save(exportPath.toStdString()))
    {
        QMessageBox::warning(this, "Export image",
                             "Could not export this image to a temporary NIfTI file, which the "
                             "segmentation tools need in order to read it.");
        return m_path;
    }

    m_nativeImagePath = exportPath.toStdString();
    m_nativeImageSource = m_path;
    std::cerr << "ManualSeedSelector::nativeImagePath: exported '" << m_path << "' to '"
              << m_nativeImagePath << "' for the external tools\n";
    return m_nativeImagePath;
}

NpzImportOptions ManualSeedSelector::numpyOptionsForMask() const
{
    NpzImportOptions options;
    if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
    {
        const ImageData &current = m_images[static_cast<size_t>(m_currentImageIndex)];
        if (current.isNumpy)
        {
            // Only the reading convention carries over; the array name and
            // channel belong to the mask file, not to the image.
            options.axisOrder = current.npzOptions.axisOrder;
            for (int i = 0; i < 3; ++i)
                options.flip[i] = current.npzOptions.flip[i];
        }
    }
    if (m_image.getSizeX() > 0)
    {
        options.spacing[0] = m_image.getSpacingX();
        options.spacing[1] = m_image.getSpacingY();
        options.spacing[2] = m_image.getSpacingZ();
    }
    return options;
}

void ManualSeedSelector::openImage()
{
    QStringList files = QFileDialog::getOpenFileNames(
        this, "Open Images", "",
        imageOpenFileFilter());
    if (files.isEmpty())
        return;

    int duplicateCount = 0;
    int missingCount = 0;
    const int added = addImagesToList(files, &duplicateCount, &missingCount);

    if (m_statusLabel)
    {
        QString status = QString("Added %1 image(s)").arg(added);
        if (duplicateCount > 0)
            status += QString(", %1 duplicate(s) skipped").arg(duplicateCount);
        if (missingCount > 0)
            status += QString(", %1 missing file(s) skipped").arg(missingCount);
        m_statusLabel->setText(status);
    }
}

void ManualSeedSelector::openImagesFromCsv()
{
    const QString csvPath = QFileDialog::getOpenFileName(this, "Open CSV with image paths", "", "CSV files (*.csv);;All files (*)");
    if (csvPath.isEmpty())
        return;

    QString errorMessage;
    const QStringList paths = extractNiftiPathsFromCsv(csvPath, &errorMessage);
    if (paths.isEmpty())
    {
        QMessageBox::warning(this, "Open CSV", errorMessage.isEmpty() ? "No valid image paths were found in the selected CSV." : errorMessage);
        return;
    }

    int duplicateCount = 0;
    int missingCount = 0;
    const int added = addImagesToList(paths, &duplicateCount, &missingCount);

    QString summary = QString("CSV processed successfully.\nDetected paths: %1\nAdded images: %2")
                          .arg(paths.size())
                          .arg(added);
    if (duplicateCount > 0)
        summary += QString("\nDuplicates skipped: %1").arg(duplicateCount);
    if (missingCount > 0)
        summary += QString("\nMissing files skipped: %1").arg(missingCount);

    if (m_statusLabel)
        m_statusLabel->setText(QString("CSV imported: %1 added, %2 duplicate(s), %3 missing")
                                   .arg(added)
                                   .arg(duplicateCount)
                                   .arg(missingCount));

    if (added == 0)
        QMessageBox::warning(this, "Open CSV", summary);
    else
        QMessageBox::information(this, "Open CSV", summary);
}

void ManualSeedSelector::openMasksFromCsv()
{
    const bool hadImage = hasImage();
    const QString csvPath = QFileDialog::getOpenFileName(this, "Open CSV with mask paths", "", "CSV files (*.csv);;All files (*)");
    if (csvPath.isEmpty())
        return;

    QString errorMessage;
    const QStringList paths = extractNiftiPathsFromCsv(csvPath, &errorMessage);
    if (paths.isEmpty())
    {
        QMessageBox::warning(this, "Open CSV", errorMessage.isEmpty() ? "No valid image paths were found in the selected CSV." : errorMessage);
        return;
    }

    int duplicateCount = 0;
    int missingCount = 0;
    const int added = addMaskPathsToCurrentContext(paths, &duplicateCount, &missingCount);
    const int targetImageIndex = resolveMaskTargetImageIndex();
    const QString targetLabel = (targetImageIndex >= 0) ? "current image" : "global mask list";

    QString summary = QString("CSV processed successfully.\nDetected paths: %1\nAdded masks to %2: %3")
                          .arg(paths.size())
                          .arg(targetLabel)
                          .arg(added);
    if (duplicateCount > 0)
        summary += QString("\nDuplicates skipped: %1").arg(duplicateCount);
    if (missingCount > 0)
        summary += QString("\nMissing files skipped: %1").arg(missingCount);

    if (m_statusLabel)
        m_statusLabel->setText(QString("Mask CSV imported: %1 added, %2 duplicate(s), %3 missing")
                                   .arg(added)
                                   .arg(duplicateCount)
                                   .arg(missingCount));

    if (added == 0)
        QMessageBox::warning(this, "Open CSV", summary);
    else
        QMessageBox::information(this, "Open CSV", summary);

    if (!hadImage && added > 0)
    {
        for (const QString &candidate : paths)
        {
            const QString abs = QFileInfo(candidate).absoluteFilePath();
            if (QFileInfo::exists(abs))
            {
                // No image to look at: show the first mask straight away.
                if (loadMaskFromFile(abs.toStdString()))
                    setActiveMaskVisible();
                updateViews();
                break;
            }
        }
    }
}

int ManualSeedSelector::addImagesToList(const QStringList &paths, int *duplicateCount, int *missingCount)
{
    if (duplicateCount)
        *duplicateCount = 0;
    if (missingCount)
        *missingCount = 0;
    if (paths.isEmpty())
        return 0;

    std::unordered_set<std::string> existing;
    existing.reserve(m_images.size() + paths.size());
    for (const ImageData &image : m_images)
    {
        const QString normalized = QFileInfo(QString::fromStdString(image.imagePath)).absoluteFilePath();
        existing.insert(normalized.toStdString());
    }

    int firstAddedIndex = -1;
    int added = 0;

    for (const QString &entry : paths)
    {
        const QString cleaned = normalizeCsvCell(entry);
        if (cleaned.isEmpty())
            continue;

        const QFileInfo fileInfo(cleaned);
        const QString normalized = QDir::cleanPath(fileInfo.absoluteFilePath());
        const std::string key = normalized.toStdString();

        if (existing.find(key) != existing.end())
        {
            if (duplicateCount)
                ++(*duplicateCount);
            continue;
        }
        if (!QFileInfo::exists(normalized))
        {
            if (missingCount)
                ++(*missingCount);
            continue;
        }

        ImageData imageData;
        imageData.imagePath = key;
        imageData.color = getColorForImageIndex(static_cast<int>(m_images.size()));
        // Settle how to read a numpy container now, while the user is here to
        // answer; the choice is then reused each time the entry is selected.
        if (NiftiImage::isNumpyPath(key))
        {
            if (!NpzImportDialog::chooseOptions(this, normalized, imageData.npzOptions))
                continue;
            imageData.isNumpy = true;
        }
        m_images.push_back(std::move(imageData));

        const QString filename = QFileInfo(normalized).fileName();
        QListWidgetItem *item = new QListWidgetItem(filename.isEmpty() ? normalized : filename);
        item->setData(Qt::UserRole, QFileInfo(normalized).absoluteFilePath());
        m_niftiList->addItem(item);
        if (firstAddedIndex < 0)
            firstAddedIndex = m_niftiList->count() - 1;

        existing.insert(key);
        ++added;
    }

    if (added > 0)
        renumberNiftiListItems();

    if (added > 0 && firstAddedIndex >= 0)
        m_niftiList->setCurrentRow(firstAddedIndex);

    return added;
}

bool ManualSeedSelector::appendNiftiImagePath(const QString &path, bool *isDuplicate)
{
    if (isDuplicate)
        *isDuplicate = false;

    const QString normalized = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (!QFileInfo::exists(normalized))
        return false;

    const std::string key = normalized.toStdString();
    for (const ImageData &imageData : m_images)
    {
        const QString existing = QDir::cleanPath(QFileInfo(QString::fromStdString(imageData.imagePath)).absoluteFilePath());
        if (existing == normalized)
        {
            if (isDuplicate)
                *isDuplicate = true;
            return false;
        }
    }

    ImageData imageData;
    imageData.imagePath = key;
    imageData.color = getColorForImageIndex(static_cast<int>(m_images.size()));
    m_images.push_back(std::move(imageData));

    const QString fileName = QFileInfo(normalized).fileName();
    QListWidgetItem *item = new QListWidgetItem(fileName.isEmpty() ? normalized : fileName);
    item->setData(Qt::UserRole, normalized);
    m_niftiList->addItem(item);
    renumberNiftiListItems();
    return true;
}

void ManualSeedSelector::renumberNiftiListItems()
{
    if (!m_niftiList)
        return;

    for (int i = 0; i < m_niftiList->count(); ++i)
    {
        QListWidgetItem *item = m_niftiList->item(i);
        if (!item)
            continue;
        const QString path = QFileInfo(item->data(Qt::UserRole).toString()).absoluteFilePath();
        const QString fileName = QFileInfo(path).fileName();
        const QString baseText = fileName.isEmpty() ? path : fileName;
        item->setText(QString("%1. %2").arg(i + 1).arg(displayNameForPath(path, baseText)));
    }
}

QString ManualSeedSelector::displayNameForPath(const QString &absolutePath, const QString &fallback) const
{
    const QString key = QDir::cleanPath(QFileInfo(absolutePath).absoluteFilePath());
    const auto it = m_displayNameOverrides.find(key);
    if (it != m_displayNameOverrides.end() && !it->second.isEmpty())
        return it->second;
    return fallback;
}

void ManualSeedSelector::promptRenameListItem(QListWidget *list, QListWidgetItem *item)
{
    if (!list || !item)
        return;

    const QString absPath = QDir::cleanPath(QFileInfo(item->data(kPathRole).toString().trimmed()).absoluteFilePath());
    if (absPath.isEmpty())
        return;

    const QString fileName = QFileInfo(absPath).fileName();
    const QString currentName = displayNameForPath(absPath, fileName);

    bool ok = false;
    const QString newName = QInputDialog::getText(this, "Rename", "Display name:",
                                                  QLineEdit::Normal, currentName, &ok)
                                .trimmed();
    if (!ok || newName.isEmpty() || newName == currentName)
        return;

    // Display-only rename; the file on disk is never touched. Reverting to the
    // original file name clears the override so the default is shown again.
    if (newName == fileName)
        m_displayNameOverrides.erase(absPath);
    else
        m_displayNameOverrides[absPath] = newName;

    renumberNiftiListItems();
    updateMaskSeedLists();
    if (m_statusLabel)
        m_statusLabel->setText(QString("Renamed to %1").arg(newName));
}

int ManualSeedSelector::resolveMaskTargetImageIndex() const
{
    if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
        return m_currentImageIndex;

    if (m_niftiList)
    {
        const int row = m_niftiList->currentRow();
        if (row >= 0 && row < static_cast<int>(m_images.size()))
            return row;
    }

    return -1;
}

int ManualSeedSelector::addMaskPathsToCurrentContext(const QStringList &paths, int *duplicateCount, int *missingCount)
{
    if (duplicateCount)
        *duplicateCount = 0;
    if (missingCount)
        *missingCount = 0;
    if (paths.isEmpty())
        return 0;

    const int targetImageIndex = resolveMaskTargetImageIndex();
    std::vector<std::string> &targetPaths = (targetImageIndex >= 0)
                                                ? m_images[static_cast<size_t>(targetImageIndex)].maskPaths
                                                : m_unassignedMaskPaths;

    std::unordered_set<std::string> existing;
    existing.reserve(targetPaths.size() + paths.size());
    for (const std::string &path : targetPaths)
    {
        const QString normalized = QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath());
        existing.insert(normalized.toStdString());
    }

    int added = 0;
    for (const QString &entry : paths)
    {
        const QString cleaned = normalizeCsvCell(entry);
        if (cleaned.isEmpty())
            continue;

        const QString normalized = QDir::cleanPath(QFileInfo(cleaned).absoluteFilePath());
        if (!QFileInfo::exists(normalized))
        {
            if (missingCount)
                ++(*missingCount);
            continue;
        }

        const std::string key = normalized.toStdString();
        if (existing.find(key) != existing.end())
        {
            if (duplicateCount)
                ++(*duplicateCount);
            continue;
        }

        targetPaths.push_back(key);
        existing.insert(key);
        ++added;
    }

    updateMaskSeedLists();
    return added;
}

QStringList ManualSeedSelector::extractNiftiPathsFromCsv(const QString &csvPath, QString *errorMessage)
{
    if (errorMessage)
        errorMessage->clear();

    QFile csvFile(csvPath);
    if (!csvFile.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        if (errorMessage)
            *errorMessage = QString("Failed to open CSV file:\n%1").arg(csvPath);
        return {};
    }

    QTextStream stream(&csvFile);
    QString headerLine;
    while (!stream.atEnd() && headerLine.trimmed().isEmpty())
        headerLine = stream.readLine();

    if (headerLine.trimmed().isEmpty())
    {
        if (errorMessage)
            *errorMessage = "CSV appears to be empty.";
        return {};
    }

    const QStringList headers = parseCsvRow(headerLine);
    if (headers.isEmpty())
    {
        if (errorMessage)
            *errorMessage = "CSV header could not be parsed.";
        return {};
    }

    std::vector<QStringList> rows;
    rows.reserve(512);
    std::vector<int> imagePathCounts(headers.size(), 0);

    while (!stream.atEnd())
    {
        QString line = stream.readLine();
        if (line.trimmed().isEmpty())
            continue;

        QStringList columns = parseCsvRow(line);
        if (columns.size() < headers.size())
        {
            while (columns.size() < headers.size())
                columns.push_back(QString());
        }
        if (columns.size() > headers.size())
            columns = columns.mid(0, headers.size());

        for (int i = 0; i < columns.size(); ++i)
        {
            if (isImagePathCell(columns[i]))
                ++imagePathCounts[i];
        }

        rows.push_back(columns);
    }

    if (rows.empty())
    {
        if (errorMessage)
            *errorMessage = "CSV has no data rows.";
        return {};
    }

    const int pathColumn = chooseImageColumn(headers, imagePathCounts);
    if (pathColumn < 0)
    {
        if (errorMessage)
            *errorMessage = "Could not find a column containing image paths (.nii, .nii.gz, .npz, .npy, DICOM, .png, .jpg, .bmp, .tif).";
        return {};
    }

    const QDir baseDir = QFileInfo(csvPath).dir();
    QStringList extractedPaths;
    extractedPaths.reserve(static_cast<int>(rows.size()));
    std::unordered_set<std::string> uniquePaths;
    uniquePaths.reserve(rows.size());

    for (const QStringList &row : rows)
    {
        if (pathColumn < 0 || pathColumn >= row.size())
            continue;

        const QString rawPath = normalizeCsvCell(row[pathColumn]);
        if (!isImagePathCell(rawPath))
            continue;

        const QFileInfo rowPathInfo(rawPath);
        const QString resolvedPath = rowPathInfo.isAbsolute()
                                         ? QDir::cleanPath(rowPathInfo.filePath())
                                         : QDir::cleanPath(baseDir.absoluteFilePath(rawPath));
        const std::string key = resolvedPath.toStdString();
        if (uniquePaths.insert(key).second)
            extractedPaths.push_back(resolvedPath);
    }

    if (extractedPaths.isEmpty() && errorMessage)
        *errorMessage = QString("Column '%1' was found, but no valid image paths were extracted.").arg(headers[pathColumn]);

    return extractedPaths;
}

void ManualSeedSelector::autoDetectAssociatedFilesForImage(int imageIndex, bool force)
{
    if (!m_autoDetectAssociatedFiles && !force)
        return;

    if (imageIndex < 0 || imageIndex >= static_cast<int>(m_images.size()))
        return;

    ImageData &imageData = m_images[imageIndex];
    const QString imagePath = QDir::cleanPath(QFileInfo(QString::fromStdString(imageData.imagePath)).absoluteFilePath());
    const QDir imageDir = QFileInfo(imagePath).dir();
    if (!imageDir.exists())
        return;
    const QString currentImageBaseName = stripImageSuffix(QFileInfo(imagePath).fileName()).trimmed().toLower();

    std::vector<std::string> detectedMaskPaths;
    std::vector<std::string> detectedSeedPaths;
    detectedMaskPaths.reserve(32);
    detectedSeedPaths.reserve(32);

    std::unordered_set<std::string> maskKeys;
    std::unordered_set<std::string> seedKeys;
    maskKeys.reserve(64);
    seedKeys.reserve(64);

    auto appendUniqueExistingPath = [](const std::string &rawPath, std::vector<std::string> &target, std::unordered_set<std::string> &keySet)
    {
        const QString absolutePath = QDir::cleanPath(QFileInfo(QString::fromStdString(rawPath)).absoluteFilePath());
        if (!QFileInfo::exists(absolutePath))
            return;
        const std::string key = absolutePath.toStdString();
        if (keySet.insert(key).second)
            target.push_back(key);
    };

    const QFileInfoList files = imageDir.entryInfoList(QDir::Files | QDir::Readable | QDir::NoSymLinks, QDir::Name | QDir::IgnoreCase);
    for (const QFileInfo &fileInfo : files)
    {
        const QString fileName = fileInfo.fileName();
        const std::string absolutePath = QDir::cleanPath(fileInfo.absoluteFilePath()).toStdString();

        if (isMaskFilenameCandidate(fileName))
        {
            const QString candidateBaseName = stripImageSuffix(fileName).trimmed().toLower();
            if (candidateBaseName != currentImageBaseName)
            {
                if (maskKeys.insert(absolutePath).second)
                    detectedMaskPaths.push_back(absolutePath);
            }
        }
        if (isSeedFilenameCandidate(fileName))
        {
            if (seedKeys.insert(absolutePath).second)
                detectedSeedPaths.push_back(absolutePath);
        }
    }

    // Preserve already-associated files (for example, manually loaded files outside the image folder).
    for (const std::string &existingMaskPath : imageData.maskPaths)
        appendUniqueExistingPath(existingMaskPath, detectedMaskPaths, maskKeys);
    for (const std::string &existingSeedPath : imageData.seedPaths)
        appendUniqueExistingPath(existingSeedPath, detectedSeedPaths, seedKeys);

    imageData.maskPaths = std::move(detectedMaskPaths);
    imageData.seedPaths = std::move(detectedSeedPaths);
}

bool ManualSeedSelector::autoLoadAnatomyMasksForCurrentImage(QString *summary)
{
    if (summary)
        summary->clear();

    if (m_currentImageIndex < 0 || m_currentImageIndex >= static_cast<int>(m_images.size()))
        return false;
    if (!hasImage())
        return false;

    const unsigned int imageSX = m_image.getSizeX();
    const unsigned int imageSY = m_image.getSizeY();
    const unsigned int imageSZ = m_image.getSizeZ();
    if (imageSX == 0 || imageSY == 0 || imageSZ == 0)
        return false;

    const QString imageBaseName = stripImageSuffix(QFileInfo(QString::fromStdString(m_images[static_cast<size_t>(m_currentImageIndex)].imagePath)).fileName()).trimmed().toLower();
    if (imageBaseName.isEmpty())
        return false;

    std::vector<std::string> candidatePaths;
    std::unordered_set<std::string> seen;
    auto appendPath = [&candidatePaths, &seen](const std::string &rawPath)
    {
        const QString absPath = QFileInfo(QString::fromStdString(rawPath)).absoluteFilePath();
        if (absPath.isEmpty() || !QFileInfo::exists(absPath))
            return;
        const std::string key = QDir::cleanPath(absPath).toStdString();
        if (seen.insert(key).second)
            candidatePaths.push_back(key);
    };

    for (const std::string &p : m_images[static_cast<size_t>(m_currentImageIndex)].maskPaths)
        appendPath(p);
    for (const std::string &p : m_unassignedMaskPaths)
        appendPath(p);

    if (candidatePaths.empty())
        return false;

    struct AnatomyMatch
    {
        std::string path;
        bool found = false;
    };

    // LUNAS writes one labelmap, lungs_<case> (1 left, 2 right, 3 airway); merge_lung_masks
    // writes lung_<case> with the same labels. The split files are older outputs.
    AnatomyMatch labelmapMatch, mergedMatch, leftMatch, rightMatch, tracheaMatch;
    for (const std::string &path : candidatePaths)
    {
        const QString fileName = QFileInfo(QString::fromStdString(path)).fileName();
        if (!isMaskFilenameCandidate(fileName))
            continue;
        const QString base = stripImageSuffix(fileName).trimmed().toLower();
        if (!base.contains(imageBaseName))
            continue;

        if (!labelmapMatch.found && base == QString("lungs_") + imageBaseName)
        {
            labelmapMatch.path = path;
            labelmapMatch.found = true;
        }
        else if (!mergedMatch.found && base == QString("lung_") + imageBaseName)
        {
            mergedMatch.path = path;
            mergedMatch.found = true;
        }
        else if (!leftMatch.found && base.contains("left_lung"))
        {
            leftMatch.path = path;
            leftMatch.found = true;
        }
        else if (!rightMatch.found && base.contains("right_lung"))
        {
            rightMatch.path = path;
            rightMatch.found = true;
        }
        else if (!tracheaMatch.found && base.contains("trachea"))
        {
            tracheaMatch.path = path;
            tracheaMatch.found = true;
        }
    }

    if (!labelmapMatch.found && !mergedMatch.found && !leftMatch.found && !rightMatch.found && !tracheaMatch.found)
        return false;

    const size_t imagePlane = static_cast<size_t>(imageSX) * static_cast<size_t>(imageSY);
    const size_t imageTotal = imagePlane * static_cast<size_t>(imageSZ);
    m_maskData.assign(imageTotal, 0);
    m_maskHistory.reset(true); // rebuilt from files, so nothing in it is unsaved work
    m_maskDimX = imageSX;
    m_maskDimY = imageSY;
    m_maskDimZ = imageSZ;
    m_maskSpacingX = m_image.getSpacingX();
    m_maskSpacingY = m_image.getSpacingY();
    m_maskSpacingZ = m_image.getSpacingZ();

    using MaskImageType = itk::Image<int32_t, 3>;
    using MaskReaderType = itk::ImageFileReader<MaskImageType>;

    // labelValue 0 keeps the file's own values, for a labelmap
    auto applyMask = [&](const std::string &maskPath, int labelValue, const QString &anatomyName) -> bool
    {
        try
        {
            MaskReaderType::Pointer reader = MaskReaderType::New();
            reader->SetFileName(maskPath);
            reader->Update();
            MaskImageType::Pointer img = reader->GetOutput();
            if (!img)
                return false;

            const auto region = img->GetLargestPossibleRegion();
            const auto size = region.GetSize();
            const unsigned int sx = static_cast<unsigned int>(size[0]);
            const unsigned int sy = static_cast<unsigned int>(size[1]);
            const unsigned int sz = static_cast<unsigned int>(size[2]);
            if (sx != imageSX || sy != imageSY || sz == 0)
            {
                if (m_statusLabel)
                {
                    m_statusLabel->setText(QString("Skipping %1 auto-mask: incompatible dimensions (%2x%3x%4 vs %5x%6x%7).")
                                               .arg(anatomyName)
                                               .arg(sx)
                                               .arg(sy)
                                               .arg(sz)
                                               .arg(imageSX)
                                               .arg(imageSY)
                                               .arg(imageSZ));
                }
                return false;
            }

            const size_t srcPlane = static_cast<size_t>(sx) * static_cast<size_t>(sy);
            const size_t srcTotal = srcPlane * static_cast<size_t>(sz);
            std::vector<int> srcMask(srcTotal, 0);
            itk::ImageRegionConstIterator<MaskImageType> it(img, region);
            size_t idx = 0;
            for (it.GoToBegin(); !it.IsAtEnd(); ++it, ++idx)
                srcMask[idx] = static_cast<int>(it.Get());

            if (sz == imageSZ)
            {
                for (size_t i = 0; i < imageTotal; ++i)
                {
                    if (srcMask[i] != 0)
                        m_maskData[i] = labelValue > 0 ? labelValue : srcMask[i];
                }
            }
            else
            {
                for (unsigned int z = 0; z < imageSZ; ++z)
                {
                    const unsigned int srcZ = mapDepthIndex(z, imageSZ, sz);
                    const size_t srcOffset = static_cast<size_t>(srcZ) * srcPlane;
                    const size_t dstOffset = static_cast<size_t>(z) * imagePlane;
                    for (size_t i = 0; i < imagePlane; ++i)
                    {
                        if (srcMask[srcOffset + i] != 0)
                            m_maskData[dstOffset + i] = labelValue > 0 ? labelValue : srcMask[srcOffset + i];
                    }
                }
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    };

    int loadedCount = 0;
    QStringList loadedNames;
    const AnatomyMatch &singleMatch = labelmapMatch.found ? labelmapMatch : mergedMatch;
    if (singleMatch.found && applyMask(singleMatch.path, 0, "lungs"))
    {
        ++loadedCount;
        loadedNames.push_back(QFileInfo(QString::fromStdString(singleMatch.path)).fileName());
    }
    else
    {
        // Legacy split files. Deterministic order; trachea last so it wins in overlaps.
        if (leftMatch.found && applyMask(leftMatch.path, 1, "left_lung"))
        {
            ++loadedCount;
            loadedNames.push_back("left_lung");
        }
        if (rightMatch.found && applyMask(rightMatch.path, 2, "right_lung"))
        {
            ++loadedCount;
            loadedNames.push_back("right_lung");
        }
        if (tracheaMatch.found && applyMask(tracheaMatch.path, 3, "trachea"))
        {
            ++loadedCount;
            loadedNames.push_back("trachea");
        }
    }

    if (loadedCount == 0)
    {
        m_maskData.clear();
        m_maskHistory.reset(true);
        m_maskDimX = 0;
        m_maskDimY = 0;
        m_maskDimZ = 0;
        return false;
    }

    if (m_show3DCheck && !m_show3DCheck->isChecked())
    {
        QSignalBlocker blocker(m_show3DCheck);
        m_show3DCheck->setChecked(true);
        m_enable3DView = true;
        if (m_mask3DView)
            m_mask3DView->setMaskVisible(true);
    }

    m_mask3DDirty = true;
    rebuildMaskLabelFilter();
    if (summary)
        *summary = QString("Auto-loaded anatomy masks: %1").arg(loadedNames.join(", "));
    return true;
}

bool ManualSeedSelector::saveImageToFile(const std::string &path)
{
    if (m_image.getSizeX() == 0 || m_image.getSizeY() == 0 || m_image.getSizeZ() == 0)
    {
        QMessageBox::warning(this, "Save Image", "No image loaded.");
        return false;
    }

    std::string outpath = path;
    auto has_suffix = [](const std::string &p, const std::string &suf)
    {
        if (p.size() < suf.size())
            return false;
        return p.compare(p.size() - suf.size(), suf.size(), suf) == 0;
    };
    if (!has_suffix(outpath, ".nii") && !has_suffix(outpath, ".nii.gz"))
    {
        outpath += ".nii.gz";
    }

    if (!m_image.save(outpath))
    {
        QMessageBox::critical(this, "Save Image", "Failed to save image.");
        return false;
    }
    return true;
}

// =============================================================================
// SEEDS I/O
// =============================================================================

void ManualSeedSelector::saveSeeds()
{
    QString f = QFileDialog::getSaveFileName(this, "Save Seeds", "", "Text files (*.txt);;All files (*)");
    if (f.isEmpty())
        return;
    std::ofstream out(f.toStdString());
    if (!out)
    {
        QMessageBox::warning(this, "Save Seeds", "Failed to open file for writing.");
        return;
    }
    for (auto &s : m_seeds)
    {
        out << s.x << " " << s.y << " " << s.z << " " << s.label << " " << s.internal;
        if (!s.note.empty())
            out << " # " << s.note;
        out << "\n";
    }
    out.close();
}

void ManualSeedSelector::loadSeeds()
{
    QString f = QFileDialog::getOpenFileName(this, "Load Seeds", "", "Text files (*.txt);;All files (*)");
    if (f.isEmpty())
        return;
    std::string path = f.toStdString();
    if (loadSeedsFromFile(path))
    {
        // Add to current image's seed list if we have a current image
        if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
        {
            m_images[m_currentImageIndex].seedPaths.push_back(path);
            updateMaskSeedLists();
        }
    }
}

bool ManualSeedSelector::loadSeedsFromFile(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in || !in.is_open())
    {
        QMessageBox::warning(this, "Load Seeds", "Failed to open file for reading.");
        return false;
    }

    // Read entire file
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    m_seeds.clear();
    m_seedSliceIndex.invalidate();
    m_seedSourcePath = QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath()).toStdString();
    int sx = static_cast<int>(m_image.getSizeX());
    int sy = static_cast<int>(m_image.getSizeY());
    int sz = static_cast<int>(m_image.getSizeZ());

    // Replace all \r\n, \r, or \n with a standard newline
    std::string normalized;
    normalized.reserve(content.size());
    for (size_t i = 0; i < content.size(); ++i)
    {
        if (content[i] == '\r')
        {
            if (i + 1 < content.size() && content[i + 1] == '\n')
                ++i; // Skip \r in \r\n
            normalized += '\n';
        }
        else if (content[i] == '\n')
        {
            normalized += '\n';
        }
        else
        {
            normalized += content[i];
        }
    }

    std::istringstream stream(normalized);
    std::string line;
    int lineCount = 0;
    int skippedLines = 0;
    bool firstLineIsCount = false;

    // Read first line
    if (std::getline(stream, line))
    {
        lineCount++;
        std::istringstream testIss(line);
        int count;
        std::string extra;
        // Try to read as single integer (seed count)
        if ((testIss >> count) && !(testIss >> extra))
        {
            std::cout << "[INFO] Seed file header indicates " << count << " seeds\n";
            firstLineIsCount = true;
        }
        else
        {
            // First line is not just a count, try to parse as seed
            Seed s;
            if (parseSeedLine(line, s))
            {
                s.x = std::max(0, std::min(s.x, sx - 1));
                s.y = std::max(0, std::min(s.y, sy - 1));
                s.z = std::max(0, std::min(s.z, sz - 1));
                s.fromFile = true;
                m_seeds.push_back(s);
            }
            else
            {
                skippedLines++;
            }
        }
    }

    // Read remaining lines
    while (std::getline(stream, line))
    {
        lineCount++;

        if (line.empty())
        {
            skippedLines++;
            continue;
        }

        Seed s;
        if (!parseSeedLine(line, s))
        {
            skippedLines++;
            continue;
        }
        // Clamp to image bounds
        s.x = std::max(0, std::min(s.x, sx - 1));
        s.y = std::max(0, std::min(s.y, sy - 1));
        s.z = std::max(0, std::min(s.z, sz - 1));
        s.fromFile = true;
        m_seeds.push_back(s);
    }

    std::cout << "[INFO] Loaded " << m_seeds.size() << " seeds from file (" << lineCount << " lines read, " << skippedLines << " skipped)\n";

    // Update views to show seeds
    updateViews();

    // Force repaint of all views
    m_axialView->update();
    m_sagittalView->update();
    m_coronalView->update();

    return true;
}

// =============================================================================
// SEED OPERATIONS
// =============================================================================

bool ManualSeedSelector::hasImage() const
{
    return m_image.getSizeX() > 0 && m_image.getSizeY() > 0 && m_image.getSizeZ() > 0;
}

// The view mouse handlers gate seed/mask painting on these. With the sidebar
// layout there is no "active tab", so they now reflect the explicit interaction
// tool chosen in the Navigate/Seeds/Mask selector. Names kept to avoid churning
// the ~20 call sites in the mouse handlers.
bool ManualSeedSelector::isSeedsTabActive() const
{
    return m_activeTool == InteractionTool::Seeds;
}

bool ManualSeedSelector::isMaskTabActive() const
{
    return m_activeTool == InteractionTool::Mask;
}

void ManualSeedSelector::setActiveTool(InteractionTool tool)
{
    m_activeTool = tool;
    if (m_mask3DView)
        m_mask3DView->setSeedRectangleEraseEnabled(isSeedsTabActive() && m_seedMode == 2);
}

void ManualSeedSelector::expandDefaultSections()
{
    // Windowing and seeds are what a session starts with; the rest is one click
    // away. Opening all five at once is what made the sidebar unreadable.
    static const QStringList kDefaultOpen{"windowLevel", "seeds"};

    for (CollapsibleSection *sec : m_toolSections)
    {
        if (sec)
            sec->setExpanded(kDefaultOpen.contains(sec->sectionName()));
    }
}

void ManualSeedSelector::closeEvent(QCloseEvent *event)
{
    MaskEditLoss loss;
    loss.everything = true;
    if (!confirmMaskEditLoss("Closing the window", loss))
    {
        event->ignore();
        return;
    }
    // Everything unsaved was saved or let go just now, so this session's copies are stale.
    waitForAutosave();
    for (const QString &pair : std::as_const(m_sessionAutosaves))
        mask_autosave::remove(pair.section('\n', 0, 0), pair.section('\n', 1));
    m_sessionAutosaves.clear();
    saveUiState();
    QMainWindow::closeEvent(event);
}

void ManualSeedSelector::saveUiState()
{
    QSettings settings;
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/state", saveState());
    if (m_mainSplitter)
        settings.setValue("splitter/main", m_mainSplitter->saveState());
    if (m_contentSplitter)
        settings.setValue("splitter/content", m_contentSplitter->saveState());
    if (m_sidebarSplitter)
        settings.setValue("splitter/sidebar", m_sidebarSplitter->saveState());
    for (CollapsibleSection *sec : m_toolSections)
    {
        if (!sec)
            continue;
        settings.setValue(QString("section/%1/expanded").arg(sec->sectionName()), sec->isExpanded());
        if (sec->isResizable())
            settings.setValue(QString("section/%1/height").arg(sec->sectionName()), sec->bodyHeight());
    }
}

void ManualSeedSelector::restoreUiState()
{
    QSettings settings;

    const QByteArray geometry = settings.value("window/geometry").toByteArray();
    if (!geometry.isEmpty() && restoreGeometry(geometry))
        m_geometryRestored = true;
    const QByteArray windowState = settings.value("window/state").toByteArray();
    if (!windowState.isEmpty())
        restoreState(windowState);

    const auto restoreSplitter = [&settings](QSplitter *splitter, const QString &key)
    {
        if (!splitter)
            return;
        const QByteArray state = settings.value(key).toByteArray();
        if (!state.isEmpty())
            splitter->restoreState(state);
    };
    restoreSplitter(m_mainSplitter, "splitter/main");
    restoreSplitter(m_contentSplitter, "splitter/content");
    restoreSplitter(m_sidebarSplitter, "splitter/sidebar");

    bool anySectionRestored = false;
    for (CollapsibleSection *sec : m_toolSections)
    {
        if (!sec)
            continue;
        const QString key = QString("section/%1/expanded").arg(sec->sectionName());
        if (settings.contains(key))
        {
            sec->setExpanded(settings.value(key).toBool());
            anySectionRestored = true;
        }
        if (sec->isResizable())
            sec->setBodyHeight(settings.value(QString("section/%1/height").arg(sec->sectionName()), 0).toInt());
    }

    // Nothing persisted means a first run. Once a session has saved its own
    // expansion choices, those win.
    if (!anySectionRestored)
        expandDefaultSections();
}

void ManualSeedSelector::setRulerEnabled(bool enabled)
{
    m_rulerEnabled = enabled;
    if (!enabled)
        clearRulerMeasurements();
    updateRulerCursor();
    requestViewUpdate(true);

    if (m_statusLabel)
    {
        m_statusLabel->setText(enabled
                                   ? "Ruler enabled. Drag with the left mouse button on any slice view to measure real distance."
                                   : "Ruler disabled.");
    }
}

void ManualSeedSelector::clearRulerMeasurements()
{
    m_axialRuler = RulerMeasurement{};
    m_sagittalRuler = RulerMeasurement{};
    m_coronalRuler = RulerMeasurement{};
}

void ManualSeedSelector::updateRulerCursor()
{
    const Qt::CursorShape cursorShape = m_rulerEnabled ? Qt::CrossCursor : Qt::ArrowCursor;
    for (OrthogonalView *view : {m_axialView, m_sagittalView, m_coronalView})
    {
        if (!view)
            continue;
        view->setCursor(cursorShape);
    }
}

ManualSeedSelector::RulerMeasurement &ManualSeedSelector::rulerForPlane(SlicePlane plane)
{
    switch (plane)
    {
    case SlicePlane::Axial:
        return m_axialRuler;
    case SlicePlane::Sagittal:
        return m_sagittalRuler;
    case SlicePlane::Coronal:
        return m_coronalRuler;
    }

    return m_axialRuler;
}

const ManualSeedSelector::RulerMeasurement &ManualSeedSelector::rulerForPlane(SlicePlane plane) const
{
    switch (plane)
    {
    case SlicePlane::Axial:
        return m_axialRuler;
    case SlicePlane::Sagittal:
        return m_sagittalRuler;
    case SlicePlane::Coronal:
        return m_coronalRuler;
    }

    return m_axialRuler;
}

void ManualSeedSelector::beginRulerMeasurement(SlicePlane plane, int planeX, int planeY)
{
    if (planeX < 0 || planeY < 0)
        return;

    RulerMeasurement &ruler = rulerForPlane(plane);
    ruler.visible = true;
    ruler.dragging = true;
    ruler.start = QPoint(planeX, planeY);
    ruler.end = QPoint(planeX, planeY);

    switch (plane)
    {
    case SlicePlane::Axial:
        ruler.sliceIndex = m_axialSlider ? m_axialSlider->value() : -1;
        break;
    case SlicePlane::Sagittal:
        ruler.sliceIndex = m_sagittalSlider ? m_sagittalSlider->value() : -1;
        break;
    case SlicePlane::Coronal:
        ruler.sliceIndex = m_coronalSlider ? m_coronalSlider->value() : -1;
        break;
    }
}

void ManualSeedSelector::updateRulerMeasurement(SlicePlane plane, int planeX, int planeY, bool finalize)
{
    RulerMeasurement &ruler = rulerForPlane(plane);
    if (!ruler.dragging && !finalize)
        return;

    if (planeX >= 0 && planeY >= 0)
        ruler.end = QPoint(planeX, planeY);

    if (finalize)
        ruler.dragging = false;

    ruler.visible = true;
}

QString ManualSeedSelector::formatRulerDistance(double millimeters) const
{
    if (!std::isfinite(millimeters))
        return "n/a";

    if (millimeters >= 10.0)
        return QString("%1 mm").arg(millimeters, 0, 'f', 1);
    return QString("%1 mm").arg(millimeters, 0, 'f', 2);
}

void ManualSeedSelector::endRulerMeasurement(SlicePlane plane, int planeX, int planeY)
{
    updateRulerMeasurement(plane, planeX, planeY, true);

    const RulerMeasurement &ruler = rulerForPlane(plane);
    if (!ruler.visible || !m_statusLabel)
        return;

    double spacingU = 1.0;
    double spacingV = 1.0;
    QString viewName;
    switch (plane)
    {
    case SlicePlane::Axial:
        spacingU = m_image.getSpacingX();
        spacingV = m_image.getSpacingY();
        viewName = "Axial";
        break;
    case SlicePlane::Sagittal:
        spacingU = m_image.getSpacingY();
        spacingV = m_image.getSpacingZ();
        viewName = "Sagittal";
        break;
    case SlicePlane::Coronal:
        spacingU = m_image.getSpacingX();
        spacingV = m_image.getSpacingZ();
        viewName = "Coronal";
        break;
    }

    const double du = std::abs(static_cast<double>(ruler.end.x() - ruler.start.x())) * spacingU;
    const double dv = std::abs(static_cast<double>(ruler.end.y() - ruler.start.y())) * spacingV;
    const double total = std::hypot(du, dv);
    m_statusLabel->setText(QString("%1 ruler | %2 | Δu %3 | Δv %4")
                               .arg(viewName)
                               .arg(formatRulerDistance(total))
                               .arg(formatRulerDistance(du))
                               .arg(formatRulerDistance(dv)));
}

bool ManualSeedSelector::handleRulerMousePress(SlicePlane plane, int planeX, int planeY, Qt::MouseButton button)
{
    if (!m_rulerEnabled || button != Qt::LeftButton)
        return false;

    beginRulerMeasurement(plane, planeX, planeY);
    requestViewUpdate(true);
    return true;
}

bool ManualSeedSelector::handleRulerMouseMove(SlicePlane plane, int planeX, int planeY, Qt::MouseButtons buttons)
{
    if (!m_rulerEnabled)
        return false;

    RulerMeasurement &ruler = rulerForPlane(plane);
    if (!ruler.dragging)
        return false;

    if (!(buttons & Qt::LeftButton))
    {
        ruler.dragging = false;
        return true;
    }

    if (planeX < 0 || planeY < 0)
    {
        ruler.dragging = false;
        requestViewUpdate(true);
        return true;
    }

    updateRulerMeasurement(plane, planeX, planeY, false);
    requestViewUpdate();
    return true;
}

bool ManualSeedSelector::handleRulerMouseRelease(SlicePlane plane, int planeX, int planeY, Qt::MouseButton button)
{
    if (!m_rulerEnabled || button != Qt::LeftButton)
        return false;

    endRulerMeasurement(plane, planeX, planeY);
    return true;
}

void ManualSeedSelector::beginSliceDrag(SliceDragState &state, int coord, QSlider *slider)
{
    if (!slider || coord < 0)
    {
        state.active = false;
        return;
    }
    state.active = true;
    state.startCoord = coord;
    state.startValue = slider->value();
}

void ManualSeedSelector::updateSliceDrag(SliceDragState &state, int coord, int coordRange, QSlider *slider)
{
    if (!state.active || !slider || coord < 0 || coordRange <= 1)
        return;

    const int minValue = slider->minimum();
    const int maxValue = slider->maximum();
    if (maxValue <= minValue)
        return;

    const double normalizedDelta = static_cast<double>(coord - state.startCoord) / static_cast<double>(coordRange - 1);
    const int scaledDelta = static_cast<int>(std::round(normalizedDelta * static_cast<double>(maxValue - minValue)));
    const int targetValue = std::clamp(state.startValue + scaledDelta, minValue, maxValue);
    if (targetValue != slider->value())
        slider->setValue(targetValue);
}

void ManualSeedSelector::endSliceDrag(SliceDragState &state)
{
    state.active = false;
}

const Seed *ManualSeedSelector::findSeedNearCursor(int x, int y, int z, SlicePlane plane, int maxDistance) const
{
    if (maxDistance < 0)
        maxDistance = 0;
    const int maxDistSquared = maxDistance * maxDistance;
    const Seed *nearest = nullptr;
    int nearestDistSquared = std::numeric_limits<int>::max();
    const int slice = (plane == SlicePlane::Sagittal) ? x : (plane == SlicePlane::Coronal) ? y : z;
    for (const std::uint32_t i : seedsOnSlice(plane, slice))
    {
        const Seed &seed = m_seeds[i];
        // A seed the filter hides is not reported under the pointer either.
        if (!seedPassesTypeFilter(seed))
            continue;
        int d0 = 0;
        int d1 = 0;
        switch (plane)
        {
        case SlicePlane::Axial:
            d0 = seed.x - x;
            d1 = seed.y - y;
            break;
        case SlicePlane::Sagittal:
            d0 = seed.y - y;
            d1 = seed.z - z;
            break;
        case SlicePlane::Coronal:
            d0 = seed.x - x;
            d1 = seed.z - z;
            break;
        }

        const int distSquared = d0 * d0 + d1 * d1;
        if (distSquared > maxDistSquared || distSquared >= nearestDistSquared)
            continue;

        nearest = &seed;
        nearestDistSquared = distSquared;
        if (distSquared == 0)
            break;
    }

    return nearest;
}

const std::vector<std::uint32_t> &ManualSeedSelector::seedsOnSlice(SlicePlane plane, int slice) const
{
    m_seedSliceIndex.sync(m_seeds);
    switch (plane)
    {
    case SlicePlane::Sagittal:
        return m_seedSliceIndex.onSlice(SeedSliceIndex::AxisX, slice);
    case SlicePlane::Coronal:
        return m_seedSliceIndex.onSlice(SeedSliceIndex::AxisY, slice);
    case SlicePlane::Axial:
    default:
        return m_seedSliceIndex.onSlice(SeedSliceIndex::AxisZ, slice);
    }
}

void ManualSeedSelector::updateHoverStatus(SlicePlane plane, int x, int y, int z)
{
    if (!m_statusLabel || !hasImage())
        return;

    const int sizeX = static_cast<int>(m_image.getSizeX());
    const int sizeY = static_cast<int>(m_image.getSizeY());
    const int sizeZ = static_cast<int>(m_image.getSizeZ());
    if (x < 0 || y < 0 || z < 0 || x >= sizeX || y >= sizeY || z >= sizeZ)
    {
        showSeedNoteTip(plane, std::string());
        return;
    }

    const float voxelValue = m_image.getVoxelValue(static_cast<unsigned int>(x), static_cast<unsigned int>(y), static_cast<unsigned int>(z));
    QString viewName;
    switch (plane)
    {
    case SlicePlane::Axial:
        viewName = "Axial";
        break;
    case SlicePlane::Sagittal:
        viewName = "Sagittal";
        break;
    case SlicePlane::Coronal:
        viewName = "Coronal";
        break;
    }

    QString hoverText = QString("%1 | x:%2 y:%3 z:%4 | Voxel:%5")
                            .arg(viewName)
                            .arg(x)
                            .arg(y)
                            .arg(z)
                            .arg(QString::number(static_cast<double>(voxelValue), 'f', 3));

    if (const int label = editedLabelAt(x, y, z); label > 0)
        hoverText += QString(" | Mask: %1").arg(labelDisplayName(label));

    // 2 voxels: about the radius a seed is drawn with when the slice fits the view.
    const Seed *seed = findSeedNearCursor(x, y, z, plane, 2);
    if (seed)
    {
        const QString seedType = (seed->internal != 0) ? "internal" : "external";
        hoverText += QString(" | Seed: label %1 (%2)").arg(seed->label).arg(seedType);
        if (!seed->note.empty())
            hoverText += " | " + QString::fromStdString(seed->note);
    }
    showSeedNoteTip(plane, seed ? seed->note : std::string());

    if (solverNetworkPlaced())
    {
        // A node wins within 2.5 mm of it; otherwise whatever segment's territory this is.
        const int node = solverNodeNear(x, y, z, 2.5, false);
        const int segment = node >= 0 ? 0 : solverSegmentAtVoxel(x, y, z);
        setSolverHover(segment, node, x, y, z, static_cast<int>(plane));
        if (node >= 0)
            hoverText += QString(" | Node %1 (%2)").arg(node).arg(solverNodeKindName(solverNodeKind(m_solverNetwork, node)));
        else if (segment > 0)
            hoverText += QString(" | Segment: %1").arg(m_solverNetwork.segments[static_cast<size_t>(segment - 1)].label);
    }

    m_statusLabel->setText(hoverText);
}

// The hovered seed's note as a tooltip at the cursor; an empty note hides only a tip put up here.
void ManualSeedSelector::showSeedNoteTip(SlicePlane plane, const std::string &note)
{
    if (note.empty())
    {
        if (m_seedNoteTipShown)
            QToolTip::hideText();
        m_seedNoteTipShown = false;
        return;
    }
    QWidget *view = m_axialView;
    if (plane == SlicePlane::Sagittal)
        view = m_sagittalView;
    else if (plane == SlicePlane::Coronal)
        view = m_coronalView;
    QToolTip::showText(QCursor::pos(), QString::fromStdString(note), view);
    m_seedNoteTipShown = true;
}

void ManualSeedSelector::onAxialClicked(int x, int y, Qt::MouseButton b)
{
    if (!isSeedsTabActive())
        return;

    int z = m_axialSlider->value();
    if (b == Qt::LeftButton)
    {
        if (m_seedMode == 1)
            addSeed(x, y, z);
        else if (m_seedMode == 2)
            eraseNear(x, y, z, m_seedBrushRadius);
    }
    else if (b == Qt::RightButton)
    {
        eraseNear(x, y, z, m_seedBrushRadius);
    }
}

void ManualSeedSelector::onSagittalClicked(int x, int y, Qt::MouseButton b)
{
    if (!isSeedsTabActive())
        return;

    int x_loc = m_sagittalSlider->value();
    int y_loc = x;
    int z_loc = y;
    if (b == Qt::LeftButton)
    {
        if (m_seedMode == 1)
            addSeed(x_loc, y_loc, z_loc);
        else if (m_seedMode == 2)
            eraseNear(x_loc, y_loc, z_loc, m_seedBrushRadius);
    }
    else if (b == Qt::RightButton)
    {
        eraseNear(x_loc, y_loc, z_loc, m_seedBrushRadius);
    }
}

void ManualSeedSelector::onCoronalClicked(int x, int y, Qt::MouseButton b)
{
    if (!isSeedsTabActive())
        return;

    int y_loc = m_coronalSlider->value();
    int x_loc = x;
    int z_loc = y;
    if (b == Qt::LeftButton)
    {
        if (m_seedMode == 1)
            addSeed(x_loc, y_loc, z_loc);
        else if (m_seedMode == 2)
            eraseNear(x_loc, y_loc, z_loc, m_seedBrushRadius);
    }
    else if (b == Qt::RightButton)
    {
        eraseNear(x_loc, y_loc, z_loc, m_seedBrushRadius);
    }
}

QString ManualSeedSelector::voxelDescription(int x, int y, int z) const
{
    // The image intensity, not the mask label: HU is a property of the volume.
    const float value = m_image.getVoxelValue(static_cast<unsigned int>(x),
                                              static_cast<unsigned int>(y),
                                              static_cast<unsigned int>(z));
    // 'g' so integral CT values stay integral instead of trailing zeros.
    return QString("X: %1, Y: %2, Z: %3, HU: %4")
        .arg(x)
        .arg(y)
        .arg(z)
        .arg(QString::number(static_cast<double>(value), 'g', 6));
}

void ManualSeedSelector::showViewContextMenu(SlicePlane plane, int planeX, int planeY, const QPoint &globalPos)
{
    if (!hasImage())
        return;

    int vx = -1;
    int vy = -1;
    int vz = -1;
    switch (plane)
    {
    case SlicePlane::Axial:
        vx = planeX;
        vy = planeY;
        vz = m_axialSlider->value();
        break;
    case SlicePlane::Sagittal:
        vx = m_sagittalSlider->value();
        vy = planeX;
        vz = planeY;
        break;
    case SlicePlane::Coronal:
        vx = planeX;
        vy = m_coronalSlider->value();
        vz = planeY;
        break;
    }

    if (vx < 0 || vy < 0 || vz < 0 ||
        vx >= static_cast<int>(m_image.getSizeX()) ||
        vy >= static_cast<int>(m_image.getSizeY()) ||
        vz >= static_cast<int>(m_image.getSizeZ()))
    {
        return;
    }

    QMenu menu(this);
    QAction *copyVoxelAction = menu.addAction("Copy coordinates and value");
    QAction *pickLabelAction = nullptr;
    QAction *relabelPieceAction = nullptr;
    if (const int here = editedLabelAt(vx, vy, vz); here > 0 && here != activeLabel())
    {
        pickLabelAction = menu.addAction(QString("Paint with %1 (Ctrl+click)").arg(labelDisplayName(here)));
        relabelPieceAction = menu.addAction(QString("Give this piece of %1 the label %2")
                                                .arg(labelDisplayName(here), labelDisplayName(activeLabel())));
    }
    QAction *segmentAction = nullptr;
    QAction *nodeAction = nullptr;
    // Two voxels of slack: the click lands on the vessel wall as often as inside it.
    const int segment = solverSegmentAtVoxel(vx, vy, vz, 2);
    const int node = solverNodeNear(vx, vy, vz, 3.0, false);
    if (node >= 0 || segment > 0)
        menu.addSeparator();
    if (node >= 0)
        nodeAction = menu.addAction(QString("Select network node %1 (%2)")
                                        .arg(node)
                                        .arg(solverNodeKindName(solverNodeKind(m_solverNetwork, node))));
    if (segment > 0)
        segmentAction = menu.addAction(QString("Select network segment %1")
                                           .arg(m_solverNetwork.segments[static_cast<size_t>(segment - 1)].label));
    QAction *eraseSeedsAction = nullptr;
    if (isSeedsTabActive())
    {
        menu.addSeparator();
        eraseSeedsAction = menu.addAction("Erase seeds near this point");
    }

    QAction *selected = menu.exec(globalPos);
    if (!selected)
        return;
    if (pickLabelAction && selected == pickLabelAction)
    {
        pickActiveLabelAt(vx, vy, vz);
        return;
    }
    if (relabelPieceAction && selected == relabelPieceAction)
    {
        relabelPieceAt(vx, vy, vz, activeLabel());
        return;
    }

    if (segmentAction && selected == segmentAction)
    {
        selectSolverSegment(segment - 1, false);
        return;
    }
    if (nodeAction && selected == nodeAction)
    {
        selectSolverNode(node, true);
        return;
    }

    if (selected == copyVoxelAction)
    {
        const QString text = voxelDescription(vx, vy, vz);
        QApplication::clipboard()->setText(text);
        if (m_statusLabel)
            m_statusLabel->setText(QString("Copied: %1").arg(text));
        return;
    }

    if (eraseSeedsAction && selected == eraseSeedsAction)
    {
        eraseNear(vx, vy, vz, m_seedBrushRadius);
        if (m_statusLabel)
            m_statusLabel->setText(QString("Erased seeds near x:%1 y:%2 z:%3").arg(vx).arg(vy).arg(vz));
    }
}

void ManualSeedSelector::addSeed(int x, int y, int z)
{
    Seed s;
    s.x = x;
    s.y = y;
    s.z = z;
    s.label = m_labelSelector->value();
    s.internal = 1;
    s.fromFile = false;
    m_seeds.push_back(s);
    requestViewUpdate(false);
}

void ManualSeedSelector::eraseNear(int x, int y, int z, int r)
{
    std::vector<Seed> keep;
    for (auto &s : m_seeds)
    {
        int dx = s.x - x;
        int dy = s.y - y;
        int dz = s.z - z;
        if (dx * dx + dy * dy + dz * dz > r * r)
            keep.push_back(s);
    }
    m_seeds.swap(keep);
    m_seedSliceIndex.invalidate();
    requestViewUpdate(false);
}

QComboBox *ManualSeedSelector::makeSeedTypeFilterCombo()
{
    QComboBox *combo = new QComboBox();
    combo->addItem("All seeds", static_cast<int>(SeedTypeFilter::All));
    combo->addItem("Internal only", static_cast<int>(SeedTypeFilter::Internal));
    combo->addItem("External only", static_cast<int>(SeedTypeFilter::External));
    combo->setToolTip("Filter which seeds are shown: all, internal (object) only, or external (background) only");
    const int idx = combo->findData(static_cast<int>(m_seedTypeFilter));
    if (idx >= 0)
        combo->setCurrentIndex(idx);
    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, combo](int index)
            { setSeedTypeFilter(static_cast<SeedTypeFilter>(combo->itemData(index).toInt())); });
    m_seedTypeFilterCombos.push_back(combo);
    return combo;
}

void ManualSeedSelector::setSeedTypeFilter(SeedTypeFilter filter)
{
    m_seedTypeFilter = filter;
    const int data = static_cast<int>(filter);
    for (QComboBox *combo : m_seedTypeFilterCombos)
    {
        if (!combo)
            continue;
        const int idx = combo->findData(data);
        if (idx < 0 || idx == combo->currentIndex())
            continue;
        const bool wasBlocked = combo->blockSignals(true);
        combo->setCurrentIndex(idx);
        combo->blockSignals(wasBlocked);
    }
    updateViews();
}

void ManualSeedSelector::updateLabelColor(int label)
{
    QColor c = colorForLabel(label);
    QPixmap pm(m_labelColorIndicator->width(), m_labelColorIndicator->height());
    pm.fill(c);
    m_labelColorIndicator->setPixmap(pm);
    // A colour chip is a cell, so it takes the cell radius; a hairline separates
    // it from the field beside it without pretending to be a frame.
    m_labelColorIndicator->setStyleSheet(
        QString("border: 1px solid %1; border-radius: 5px;").arg(Theme::kHairline));
}

// =============================================================================
// WINDOW/LEVEL
// =============================================================================

void ManualSeedSelector::resetWindowToFullRange()
{
    applyWindowFromValues(m_windowGlobalMin, m_windowGlobalMax, false);
}

void ManualSeedSelector::applyWindowFromValues(float low, float high, bool fromSlider)
{
    if (m_windowGlobalMax <= m_windowGlobalMin)
        m_windowGlobalMax = m_windowGlobalMin + 1e-3f;

    float clampedLow = std::max(m_windowGlobalMin, std::min(low, m_windowGlobalMax));
    float clampedHigh = std::max(clampedLow + 1e-3f, std::min(high, m_windowGlobalMax));

    m_windowLow = clampedLow;
    m_windowHigh = clampedHigh;

    double level = 0.5 * (static_cast<double>(clampedLow) + static_cast<double>(clampedHigh));
    double width = static_cast<double>(clampedHigh - clampedLow);

    m_blockWindowSignals = true;
    if (!fromSlider && m_windowSlider)
    {
        bool prevBlocked = m_windowSlider->blockSignals(true);
        m_windowSlider->setLowerValue(windowValueToSliderTick(clampedLow, m_windowGlobalMin, m_windowGlobalMax));
        m_windowSlider->setUpperValue(windowValueToSliderTick(clampedHigh, m_windowGlobalMin, m_windowGlobalMax));
        m_windowSlider->blockSignals(prevBlocked);
    }
    if (m_windowLevelSpin)
        m_windowLevelSpin->setValue(level);
    if (m_windowWidthSpin)
        m_windowWidthSpin->setValue(width);
    m_blockWindowSignals = false;

    // A drag sends a value per input event, up to 1000 a second, faster than a redraw.
    requestViewUpdate(false, kAllPlanes);
}

// =============================================================================
// VIEW UPDATES
// =============================================================================

static QImage makeQImageFromRGB(const std::vector<unsigned char> &rgb, int w, int h)
{
    size_t expected = size_t(w) * size_t(h) * 3;
    if (rgb.size() < expected)
    {
        std::cerr << "[ERROR] makeQImageFromRGB: rgb buffer too small\n";
        return QImage();
    }
    QImage img(w, h, QImage::Format_RGB888);
    int bpl = img.bytesPerLine();
    const unsigned char *src = rgb.data();
    unsigned char *dst = img.bits();
    for (int y = 0; y < h; ++y)
    {
        std::memcpy(dst + size_t(y) * bpl, src + size_t(y) * w * 3, size_t(w * 3));
    }
    return img;
}

void ManualSeedSelector::requestViewUpdate(bool immediate, unsigned planes)
{
    m_pendingPlanes |= planes;
    if (immediate || !m_viewUpdateTimer)
    {
        if (m_viewUpdateTimer && m_viewUpdateTimer->isActive())
            m_viewUpdateTimer->stop();
        updateViews(std::exchange(m_pendingPlanes, 0u));
        return;
    }
    // Held since the last draw: the timeout draws what accumulated.
    if (m_viewUpdateTimer->isActive())
        return;
    // Still for a whole interval: draw now, so a single step is never delayed, and
    // hold whatever follows within the next one.
    m_viewUpdateTimer->start();
    updateViews(std::exchange(m_pendingPlanes, 0u));
}

void ManualSeedSelector::drawRulerOverlay(QPainter &p,
                                          float scaleX,
                                          float scaleY,
                                          const RulerMeasurement &ruler,
                                          int activeSliceIndex,
                                          double spacingU,
                                          double spacingV) const
{
    if (!m_rulerEnabled || !ruler.visible || ruler.sliceIndex != activeSliceIndex || scaleX <= 0.0f || scaleY <= 0.0f)
        return;

    const QPointF startPoint(static_cast<qreal>(ruler.start.x()) * scaleX,
                             static_cast<qreal>(ruler.start.y()) * scaleY);
    const QPointF endPoint(static_cast<qreal>(ruler.end.x()) * scaleX,
                           static_cast<qreal>(ruler.end.y()) * scaleY);

    const double du = std::abs(static_cast<double>(ruler.end.x() - ruler.start.x())) * spacingU;
    const double dv = std::abs(static_cast<double>(ruler.end.y() - ruler.start.y())) * spacingV;
    const QString label = QString("%1 | %2 x %3")
                              .arg(formatRulerDistance(std::hypot(du, dv)))
                              .arg(formatRulerDistance(du))
                              .arg(formatRulerDistance(dv));

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor rulerColor(255, 214, 10);
    p.setPen(QPen(rulerColor, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(startPoint, endPoint);
    p.setBrush(rulerColor);
    p.drawEllipse(startPoint, 3.0, 3.0);
    p.drawEllipse(endPoint, 3.0, 3.0);

    const QPointF labelAnchor = (startPoint + endPoint) * 0.5 + QPointF(10.0, -10.0);
    const QFontMetrics metrics(p.font());
    const QRect textRect = metrics.boundingRect(label);
    QRectF bubble(labelAnchor.x(),
                  labelAnchor.y() - static_cast<qreal>(textRect.height()),
                  static_cast<qreal>(textRect.width() + 14),
                  static_cast<qreal>(textRect.height() + 8));

    if (bubble.left() < 0.0)
        bubble.moveLeft(0.0);
    if (bubble.top() < 0.0)
        bubble.moveTop(0.0);
    if (bubble.right() > p.viewport().width())
        bubble.moveRight(static_cast<qreal>(p.viewport().width()));
    if (bubble.bottom() > p.viewport().height())
        bubble.moveBottom(static_cast<qreal>(p.viewport().height()));

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 175));
    p.drawRoundedRect(bubble, 5.0, 5.0);

    p.setPen(Qt::white);
    p.drawText(bubble.adjusted(7.0, 4.0, -7.0, -4.0), Qt::AlignLeft | Qt::AlignVCenter, label);
    p.restore();
}

bool ManualSeedSelector::forgetMaskPath(const QString &absolutePath, int imageIndex)
{
    const QString path = QDir::cleanPath(QFileInfo(absolutePath).absoluteFilePath());
    const std::string key = path.toStdString();
    bool removed = false;
    auto erase = [&key, &removed](std::vector<std::string> &paths)
    {
        auto it = std::find(paths.begin(), paths.end(), key);
        if (it != paths.end())
        {
            paths.erase(it);
            removed = true;
        }
    };
    for (int i = 0; i < static_cast<int>(m_images.size()); ++i)
        if (imageIndex == kEveryMaskList || imageIndex == i)
            erase(m_images[static_cast<size_t>(i)].maskPaths);
    if (imageIndex == kEveryMaskList || imageIndex < 0 || imageIndex >= static_cast<int>(m_images.size()))
        erase(m_unassignedMaskPaths);
    // A removed row has no eye left to close, so it must not stay drawn.
    dropMaskLayer(path);
    const QString activeMaskPath = QDir::cleanPath(QFileInfo(QString::fromStdString(m_loadedMaskPath)).absoluteFilePath());
    if (!m_loadedMaskPath.empty() && path == activeMaskPath)
    {
        m_loadedMaskPath.clear();
        m_pendingActiveMaskPath.clear();
        m_maskData.clear();
        m_maskHistory.reset(true);
        m_maskDimX = 0;
        m_maskDimY = 0;
        m_maskDimZ = 0;
    }
    m_mask3DDirty = true;
    updateMaskSeedLists();
    return removed;
}

bool ManualSeedSelector::dropSeedsFromFile(const QString &absolutePath)
{
    const std::string key = QDir::cleanPath(QFileInfo(absolutePath).absoluteFilePath()).toStdString();
    if (m_seedSourcePath.empty() || key != m_seedSourcePath)
        return false;
    // A seed placed by hand belongs to no group, so removing one leaves it.
    m_seeds.erase(std::remove_if(m_seeds.begin(), m_seeds.end(), [](const Seed &s)
                                 { return s.fromFile; }),
                  m_seeds.end());
    m_seedSliceIndex.invalidate();
    m_seedSourcePath.clear();
    return true;
}

void ManualSeedSelector::drawLocatedPointOverlay(QPainter &p, float scaleX, float scaleY, SlicePlane plane) const
{
    if (!m_locatedPoint.valid || scaleX <= 0.0f || scaleY <= 0.0f)
        return;

    // Still valid means all three slices cut through it; just project in-plane.
    int u = 0;
    int v = 0;
    switch (plane)
    {
    case SlicePlane::Axial:
        u = m_locatedPoint.x;
        v = m_locatedPoint.y;
        break;
    case SlicePlane::Sagittal:
        u = m_locatedPoint.y;
        v = m_locatedPoint.z;
        break;
    case SlicePlane::Coronal:
        u = m_locatedPoint.x;
        v = m_locatedPoint.z;
        break;
    }

    const QPointF center(static_cast<qreal>(u) * scaleX, static_cast<qreal>(v) * scaleY);
    const qreal gap = 3.0;
    const qreal arm = 9.0;

    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    // Dark halo under a cyan X; the centre gap keeps the voxel itself visible.
    for (int pass = 0; pass < 2; ++pass)
    {
        p.setPen(QPen(pass == 0 ? QColor(0, 0, 0, 180) : QColor(0, 229, 255),
                      pass == 0 ? 3.0 : 1.5, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(center + QPointF(-arm, -arm), center + QPointF(-gap, -gap));
        p.drawLine(center + QPointF(gap, gap), center + QPointF(arm, arm));
        p.drawLine(center + QPointF(-arm, arm), center + QPointF(-gap, gap));
        p.drawLine(center + QPointF(gap, -gap), center + QPointF(arm, -arm));
    }
    if (!m_locatedPoint.text.isEmpty())
    {
        QFont font = p.font();
        font.setBold(true);
        p.setFont(font);
        const QPointF at = center + QPointF(arm + 4.0, -arm);
        p.setPen(QColor(0, 0, 0, 200));
        p.drawText(at + QPointF(1.0, 1.0), m_locatedPoint.text);
        p.setPen(QColor(0, 229, 255));
        p.drawText(at, m_locatedPoint.text);
    }
    p.restore();
}

void ManualSeedSelector::updateViews(unsigned planes)
{
    updateMaskUndoControls(); // the buffer may have been replaced, and its history with it
    updateEditedMaskLabel();
    syncMaskListSelection();
    m_pendingPlanes &= ~planes;
    unsigned int sizeX = m_image.getSizeX();
    unsigned int sizeY = m_image.getSizeY();
    unsigned int sizeZ = m_image.getSizeZ();

    // A one-slice image hides the 3D panel; it stays dirty and catches up once shown again.
    const bool render3D = m_mask3DView && !isPlanarImage();
    if (render3D)
    {
        m_mask3DView->setVoxelSpacing(m_maskSpacingX, m_maskSpacingY, m_maskSpacingZ);
        m_mask3DView->setMaskVisible(m_enable3DView);
        m_mask3DView->setSeedsVisible(m_enable3DSeeds);
    }

    // 3D mask rendering is controlled by "Show 3D", seeds are controlled separately. A stroke
    // rebuilds the surface once, when it ends: each rebuild contours the whole volume.
    if (render3D && m_enable3DView && m_mask3DDirty && !m_lastBrushStamp)
    {
        update3DMaskView();
        m_mask3DDirty = false;
    }
    else if (render3D)
    {
        update3DSeedData();
    }

    if (sizeX == 0 || sizeY == 0 || sizeZ == 0)
    {
        // Mask-only mode: keep 3D renderer active, but clear 2D orthogonal views.
        m_axialView->setImage(QImage());
        m_sagittalView->setImage(QImage());
        m_coronalView->setImage(QImage());
        return;
    }

    int z = m_axialSlider->value();
    float lo = m_windowLow;
    float hi = m_windowHigh;
    if (hi <= lo)
    {
        lo = m_windowGlobalMin;
        hi = m_windowGlobalMax;
    }

    // The editable buffer has to sit on the image grid; the drawn masks are
    // checked one by one as they are blended.
    const bool maskDimsKnown = (m_maskDimX > 0 && m_maskDimY > 0 && m_maskDimZ > 0);
    const size_t expectedMaskTotal = maskDimsKnown ? (size_t(m_maskDimX) * size_t(m_maskDimY) * size_t(m_maskDimZ)) : 0;
    const bool maskBufferShapeValid = (!m_maskData.empty() && maskDimsKnown && m_maskData.size() == expectedMaskTotal);
    const bool maskXYMatchImage = (m_maskDimX == sizeX && m_maskDimY == sizeY);
    if (!m_maskData.empty() && !(maskBufferShapeValid && maskXYMatchImage))
    {
        std::cerr << "updateViews: mask/image mismatch in X/Y or invalid mask buffer, skipping overlay and clearing mask buffer\n";
        if (!m_loadedMaskPath.empty())
            dropMaskLayer(QString::fromStdString(m_loadedMaskPath));
        m_pendingActiveMaskPath.clear();
        m_maskData.clear();
        m_maskHistory.reset(true);
        m_maskDimX = 0;
        m_maskDimY = 0;
        m_maskDimZ = 0;
        m_maskSpacingX = m_image.getSpacingX();
        m_maskSpacingY = m_image.getSpacingY();
        m_maskSpacingZ = m_image.getSpacingZ();
        m_mask3DDirty = true;
    }

    // Display each slice with physically-correct proportions so anisotropic
    // volumes (e.g. thick-slice CT) fill the panel instead of collapsing to a
    // thin strip. Aspect = (physical height per row) / (physical width per col),
    // matching each view's image axes: axial=X,Y; sagittal=Y,Z; coronal=X,Z.
    const double spX = m_image.getSpacingX();
    const double spY = m_image.getSpacingY();
    const double spZ = m_image.getSpacingZ();
    const auto pixelAspect = [](double heightSpacing, double widthSpacing) -> double
    {
        return (widthSpacing > 0.0 && heightSpacing > 0.0) ? heightSpacing / widthSpacing : 1.0;
    };
    m_axialView->setPixelAspect(pixelAspect(spY, spX));
    m_sagittalView->setPixelAspect(pixelAspect(spZ, spY));
    m_coronalView->setPixelAspect(pixelAspect(spZ, spX));

    const int sagX = m_sagittalSlider->value();
    const int corY = m_coronalSlider->value();
    const bool composeAxial = (planes & kAxialPlane) != 0;
    const bool composeSagittal = (planes & kSagittalPlane) != 0;
    const bool composeCoronal = (planes & kCoronalPlane) != 0;
    if (composeAxial || composeSagittal || composeCoronal)
        ++m_sliceRedrawCount;

    if (composeAxial)
    {
        auto axial_rgb = m_image.getAxialSliceAsRGB(z, lo, hi);
        if (m_enableAxialMask)
            blendMaskOverlays(axial_rgb, SlicePlane::Axial, z);
        m_axialView->setImage(makeQImageFromRGB(axial_rgb, int(sizeX), int(sizeY)));
    }
    if (composeSagittal)
    {
        auto sagittal_rgb = m_image.getSagittalSliceAsRGB(sagX, lo, hi);
        if (m_enableSagittalMask)
            blendMaskOverlays(sagittal_rgb, SlicePlane::Sagittal, sagX);
        m_sagittalView->setImage(makeQImageFromRGB(sagittal_rgb, int(sizeY), int(sizeZ)));
    }
    if (composeCoronal)
    {
        auto coronal_rgb = m_image.getCoronalSliceAsRGB(corY, lo, hi);
        if (m_enableCoronalMask)
            blendMaskOverlays(coronal_rgb, SlicePlane::Coronal, corY);
        m_coronalView->setImage(makeQImageFromRGB(coronal_rgb, int(sizeX), int(sizeZ)));
    }

    // Seed overlays (visual declutter only; does not modify m_seeds)
    const int minPixelSpacing = std::max(1, m_seedDisplayMinPixelSpacing);
    const auto makeCellKey = [minPixelSpacing](int px, int py) -> std::uint64_t
    {
        const int cellX = (minPixelSpacing > 0) ? (px / minPixelSpacing) : px;
        const int cellY = (minPixelSpacing > 0) ? (py / minPixelSpacing) : py;
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cellX)) << 32) |
               static_cast<std::uint32_t>(cellY);
    };

    m_axialView->setOverlayDraw([this, z, minPixelSpacing, makeCellKey](QPainter &p, float scaleX, float scaleY)
                                {
        if (m_enableAxialSeeds)
        {
            const std::vector<std::uint32_t> &onSlice = seedsOnSlice(SlicePlane::Axial, z);
            std::unordered_set<std::uint64_t> occupiedCells;
            if (minPixelSpacing > 1)
                occupiedCells.reserve(onSlice.size());
            const int markerRadius = (minPixelSpacing >= 5) ? 1 : 2;
            for (const std::uint32_t i : onSlice)
            {
                const Seed &s = m_seeds[i];
                if (!seedPassesTypeFilter(s))
                    continue;
                const int px = static_cast<int>(std::lround(s.x * scaleX));
                const int py = static_cast<int>(std::lround(s.y * scaleY));
                if (minPixelSpacing > 1)
                {
                    if (!occupiedCells.insert(makeCellKey(px, py)).second)
                        continue;
                }
                int lbl = std::max(0, std::min(255, s.label));
                const QColor fillColor = colorForLabel(lbl);
                const QColor outlineColor = s.fromFile ? ((s.internal != 0) ? QColor(Qt::white) : QColor(Qt::black)) : fillColor;
                p.setPen(QPen(outlineColor, 1.0));
                p.setBrush(fillColor);
                p.drawEllipse(QPoint(px, py), markerRadius, markerRadius);
            }
        }
        drawRulerOverlay(p, scaleX, scaleY, m_axialRuler, z, m_image.getSpacingX(), m_image.getSpacingY());
        drawLocatedPointOverlay(p, scaleX, scaleY, SlicePlane::Axial);
        drawSolverNetworkOverlay(p, scaleX, scaleY, SlicePlane::Axial);
        drawBrushOutline(p, scaleX, scaleY, SlicePlane::Axial); });

    m_sagittalView->setOverlayDraw([this, sagX, minPixelSpacing, makeCellKey](QPainter &p, float scaleX, float scaleY)
                                   {
        if (m_enableSagittalSeeds)
        {
            const std::vector<std::uint32_t> &onSlice = seedsOnSlice(SlicePlane::Sagittal, sagX);
            std::unordered_set<std::uint64_t> occupiedCells;
            if (minPixelSpacing > 1)
                occupiedCells.reserve(onSlice.size());
            const int markerRadius = (minPixelSpacing >= 5) ? 1 : 2;
            for (const std::uint32_t i : onSlice)
            {
                const Seed &s = m_seeds[i];
                if (!seedPassesTypeFilter(s))
                    continue;
                const int px = static_cast<int>(std::lround(s.y * scaleX));
                const int py = static_cast<int>(std::lround(s.z * scaleY));
                if (minPixelSpacing > 1)
                {
                    if (!occupiedCells.insert(makeCellKey(px, py)).second)
                        continue;
                }
                int lbl = std::max(0, std::min(255, s.label));
                const QColor fillColor = colorForLabel(lbl);
                const QColor outlineColor = s.fromFile ? ((s.internal != 0) ? QColor(Qt::white) : QColor(Qt::black)) : fillColor;
                p.setPen(QPen(outlineColor, 1.0));
                p.setBrush(fillColor);
                p.drawEllipse(QPoint(px, py), markerRadius, markerRadius);
            }
        }
        drawRulerOverlay(p, scaleX, scaleY, m_sagittalRuler, sagX, m_image.getSpacingY(), m_image.getSpacingZ());
        drawLocatedPointOverlay(p, scaleX, scaleY, SlicePlane::Sagittal);
        drawSolverNetworkOverlay(p, scaleX, scaleY, SlicePlane::Sagittal);
        drawBrushOutline(p, scaleX, scaleY, SlicePlane::Sagittal); });

    m_coronalView->setOverlayDraw([this, corY, minPixelSpacing, makeCellKey](QPainter &p, float scaleX, float scaleY)
                                  {
        if (m_enableCoronalSeeds)
        {
            const std::vector<std::uint32_t> &onSlice = seedsOnSlice(SlicePlane::Coronal, corY);
            std::unordered_set<std::uint64_t> occupiedCells;
            if (minPixelSpacing > 1)
                occupiedCells.reserve(onSlice.size());
            const int markerRadius = (minPixelSpacing >= 5) ? 1 : 2;
            for (const std::uint32_t i : onSlice)
            {
                const Seed &s = m_seeds[i];
                if (!seedPassesTypeFilter(s))
                    continue;
                const int px = static_cast<int>(std::lround(s.x * scaleX));
                const int py = static_cast<int>(std::lround(s.z * scaleY));
                if (minPixelSpacing > 1)
                {
                    if (!occupiedCells.insert(makeCellKey(px, py)).second)
                        continue;
                }
                int lbl = std::max(0, std::min(255, s.label));
                const QColor fillColor = colorForLabel(lbl);
                const QColor outlineColor = s.fromFile ? ((s.internal != 0) ? QColor(Qt::white) : QColor(Qt::black)) : fillColor;
                p.setPen(QPen(outlineColor, 1.0));
                p.setBrush(fillColor);
                p.drawEllipse(QPoint(px, py), markerRadius, markerRadius);
            }
        }
        drawRulerOverlay(p, scaleX, scaleY, m_coronalRuler, corY, m_image.getSpacingX(), m_image.getSpacingZ());
        drawLocatedPointOverlay(p, scaleX, scaleY, SlicePlane::Coronal);
        drawSolverNetworkOverlay(p, scaleX, scaleY, SlicePlane::Coronal);
        drawBrushOutline(p, scaleX, scaleY, SlicePlane::Coronal); });
}

void ManualSeedSelector::jumpToVoxel(int x, int y, int z)
{
    if (!m_axialSlider || !m_sagittalSlider || !m_coronalSlider)
        return;

    // Mask is rendered in image-index space: sagittal=x, coronal=y, axial=z.
    if (x < 0 || x > m_sagittalSlider->maximum() ||
        y < 0 || y > m_coronalSlider->maximum() ||
        z < 0 || z > m_axialSlider->maximum())
    {
        return;
    }

    m_locatedPoint = {true, x, y, z};

    // Signals blocked so the views repaint once and the marker survives.
    {
        const QSignalBlocker blockAxial(m_axialSlider);
        const QSignalBlocker blockSagittal(m_sagittalSlider);
        const QSignalBlocker blockCoronal(m_coronalSlider);
        m_axialSlider->setValue(z);
        m_sagittalSlider->setValue(x);
        m_coronalSlider->setValue(y);
    }
    updateSliceLabels();
    updateViews();

    if (m_statusLabel)
        m_statusLabel->setText(QString("Located 3D point at x:%1 y:%2 z:%3").arg(x).arg(y).arg(z));
}

bool ManualSeedSelector::isPlanarImage() const
{
    return hasImage() && m_image.getSizeZ() == 1;
}

void ManualSeedSelector::applySliceLayout()
{
    // A one-slice image has no sagittal or coronal picture and no surface to contour. A grid
    // row or column with stretch keeps its share even when all of its widgets are hidden.
    const bool planar = isPlanarImage();
    m_sagittalPanel->setVisible(!planar);
    m_coronalPanel->setVisible(!planar);
    m_renderPanel->setVisible(!planar);
    m_axialSliderRow->setVisible(!planar);
    m_viewGrid->setColumnStretch(1, planar ? 0 : 1);
    m_viewGrid->setRowStretch(1, planar ? 0 : 1);
    updateSliceLabels();
    updateSegmentationScopeControls();
}

bool ManualSeedSelector::segmentCurrentSliceOnly() const
{
    return isPlanarImage() || (m_scopeCombo && m_scopeCombo->currentIndex() == kSliceScope);
}

planar::Plane ManualSeedSelector::selectedPlane() const
{
    if (isPlanarImage() || !m_planeCombo)
        return planar::Plane::Axial;
    switch (m_planeCombo->currentIndex())
    {
    case kSagittalPlaneItem:
        return planar::Plane::Sagittal;
    case kCoronalPlaneItem:
        return planar::Plane::Coronal;
    default:
        return planar::Plane::Axial;
    }
}

void ManualSeedSelector::updateMethodParamRows()
{
    if (!m_methodCombo || !m_alphaLabel || !m_alphaSpin || !m_sigmaLabel || !m_sigmaSpin || !m_blurLabel || !m_blurCombo)
        return;
    // A slice run is always Standard OIFT, whatever the disabled Method combo still shows.
    const bool slice = m_scopeCombo && m_scopeCombo->currentIndex() == kSliceScope;
    const int method = slice ? kStandardMethod : m_methodCombo->currentIndex();
    const bool showAlpha = (method == 1); // Gradient Weight
    const bool showSigma = (method == 2); // Gaussian RBF
    const bool showBlur = (method == kStandardMethod); // the only path that parses --blur
    m_alphaLabel->setVisible(showAlpha);
    m_alphaSpin->setVisible(showAlpha);
    m_sigmaLabel->setVisible(showSigma);
    m_sigmaSpin->setVisible(showSigma);
    m_blurLabel->setVisible(showBlur);
    m_blurCombo->setVisible(showBlur);
}

void ManualSeedSelector::updateSegmentationScopeControls()
{
    if (!m_scopeCombo || !m_planeCombo || !m_planeBorderBox || !m_segmentationModeCombo || !m_segmentAllBox ||
        !m_polSweepBox || !m_useGPUBox || !m_methodCombo)
        return;

    // A one-slice image has one plane to segment, its axial one.
    const bool planar = isPlanarImage();
    {
        const QSignalBlocker blockScope(m_scopeCombo);
        const QSignalBlocker blockPlane(m_planeCombo);
        m_scopeCombo->setCurrentIndex(planar ? kSliceScope : m_volumeScopeIndex);
        m_planeCombo->setCurrentIndex(planar ? kAxialPlaneItem : m_volumePlaneIndex);
    }
    const bool slice = m_scopeCombo->currentIndex() == kSliceScope;

    // A slice run is always multi-label.
    if (slice != m_sliceScopeApplied)
    {
        if (slice)
        {
            m_volumeModeIndex = m_segmentationModeCombo->currentIndex();
            m_segmentationModeCombo->setCurrentIndex(kMultiLabelMode);
        }
        else
        {
            m_segmentationModeCombo->setCurrentIndex(m_volumeModeIndex);
        }
        m_sliceScopeApplied = slice;
    }

    m_scopeCombo->setEnabled(!planar);
    m_planeCombo->setEnabled(slice && !planar);
    m_planeBorderBox->setEnabled(slice);
    // Outside slice scope, the rules the batch and method handlers apply.
    const bool batch = m_segmentAllBox->isChecked();
    m_segmentAllBox->setEnabled(!slice);
    m_polSweepBox->setEnabled(!slice && !batch);
    m_segmentationModeCombo->setEnabled(!slice && !batch);
    m_methodCombo->setEnabled(!slice);
    m_useGPUBox->setEnabled(!slice && m_methodCombo->currentIndex() == kStandardMethod);
    updateMethodParamRows();
}

void ManualSeedSelector::segmentCurrentSlice()
{
    const auto refuse = [this](const QString &reason)
    {
        if (m_statusLabel)
            m_statusLabel->setText(reason);
        appendSegmentationLog(reason);
        emit planeSegmentationFinished(false, reason);
    };
    if (!hasImage())
    {
        refuse("Open an image before segmenting a slice.");
        return;
    }
    // The paste needs the image's grid; a mask whose depth is only mapped onto it would be refused after the run.
    if (!activeMaskPending() && !m_maskData.empty() &&
        (m_maskDimX != m_image.getSizeX() || m_maskDimY != m_image.getSizeY() || m_maskDimZ != m_image.getSizeZ()))
    {
        refuse(QString("The edited mask is %1 x %2 x %3 and the image %4 x %5 x %6; a slice run needs the same grid.")
                   .arg(m_maskDimX)
                   .arg(m_maskDimY)
                   .arg(m_maskDimZ)
                   .arg(m_image.getSizeX())
                   .arg(m_image.getSizeY())
                   .arg(m_image.getSizeZ()));
        return;
    }

    const planar::Plane plane = selectedPlane();
    const QSlider *slider = m_axialSlider;
    switch (plane)
    {
    case planar::Plane::Axial:
        slider = m_axialSlider;
        break;
    case planar::Plane::Sagittal:
        slider = m_sagittalSlider;
        break;
    case planar::Plane::Coronal:
        slider = m_coronalSlider;
        break;
    }
    const std::array<int, 3> dims{static_cast<int>(m_image.getSizeX()), static_cast<int>(m_image.getSizeY()),
                                  static_cast<int>(m_image.getSizeZ())};
    planar::Geometry geometry;
    if (!planar::makeGeometry(plane, slider->value(), dims, &geometry))
    {
        refuse(QString("Slice %1 is not a %2 slice of the image.").arg(slider->value()).arg(planeName(plane)));
        return;
    }
    const QString where = QString("%1 slice %2").arg(planeName(plane)).arg(geometry.index);

    const std::vector<Seed> seeds = dedupeSeedsKeepingLatest(m_seeds);
    std::vector<Seed> planeSeeds;
    std::set<int> runLabels;
    for (const Seed &s : seeds)
    {
        int u = 0, v = 0;
        if (!planar::toPlane(geometry, {s.x, s.y, s.z}, &u, &v))
            continue;
        planeSeeds.push_back(Seed{u, v, 0, s.label, s.internal});
        if (s.label > 0)
            runLabels.insert(s.label);
    }
    const std::size_t ignored = seeds.size() - planeSeeds.size();
    appendSegmentationLog(QString("Slice run on %1: %2 seed(s) used, %3 on other slices ignored.")
                              .arg(where)
                              .arg(planeSeeds.size())
                              .arg(ignored));
    if (runLabels.empty())
    {
        refuse(QString("No object seed (label > 0) on %1.").arg(where));
        return;
    }

    const std::size_t voxelCount = std::size_t(dims[0]) * std::size_t(dims[1]) * std::size_t(dims[2]);
    std::vector<float> pixels = planar::extractPlane(geometry, m_image.buffer(), voxelCount);
    if (pixels.empty())
    {
        refuse(QString("Could not read the pixels of %1.").arg(where));
        return;
    }
    // The volume run's test: only a window moved off the full range is applied.
    const double level = getWindowLevel();
    const double width = getWindowWidth();
    const double imageMin = getImageMin();
    const double imageMax = getImageMax();
    if ((std::abs(level - (imageMax + imageMin) / 2.0) > 1.0 || std::abs(width - (imageMax - imageMin)) > 1.0) &&
        width > 0.0)
    {
        const float low = static_cast<float>(level - width / 2.0);
        const float high = static_cast<float>(level + width / 2.0);
        for (float &p : pixels)
            p = std::clamp(p, low, high);
        appendSegmentationLog(QString("Applying current window/level before segmentation (WL=%1, WW=%2).")
                                  .arg(level, 0, 'f', 1)
                                  .arg(width, 0, 'f', 1));
    }

    QString executableProblem;
    const QString executable = SegmentationRunner::resolveCpuRoiftExecutable(&executableProblem);
    if (executable.isEmpty())
    {
        refuse(executableProblem);
        return;
    }

    planar::RunRequest request;
    request.geometry = geometry;
    request.pixels = std::move(pixels);
    request.spacing = planar::planeSpacing(geometry, {m_image.getSpacingX(), m_image.getSpacingY(), m_image.getSpacingZ()});
    request.seeds = std::move(planeSeeds);
    request.borderBackground = planeBorderBackground();
    request.pol = getPolarity();
    request.niter = getNiter();
    request.percentile = getPercentile();
    request.blurPasses = getBlurPasses();
    request.executablePath = executable;
    request.cancelled = [this]() { return m_segmentationStopRequested.load(); };
    const PlaneRunPins pins{QString::fromStdString(m_path), activeMaskPath(), geometry};

    const QString initialMessage = QString("Slice segmentation of %1 started in background.").arg(where);
    // The destructor joins the worker before members go, so the task may use this; the
    // result is posted, and dropped by Qt if the window is gone by then.
    startSegmentationTask([this, request = std::move(request), pins, runLabels]() mutable
                          {
        planar::RunResult result;
        try
        {
            QTemporaryDir work(QDir::temp().filePath("roift_plane_XXXXXX"));
            if (!work.isValid())
            {
                result.message = "Could not create a temporary directory for the slice run.";
            }
            else
            {
                request.workDir = work.path();
                result = planar::segmentPlane(request);
            }
        }
        catch (const std::exception &e)
        {
            result = planar::RunResult();
            result.message = QString("The slice run failed with an unexpected error: %1").arg(e.what());
        }
        catch (...)
        {
            result = planar::RunResult();
            result.message = "The slice run failed with an unknown error.";
        }
        QMetaObject::invokeMethod(this,
                                  [this, pins, runLabels, result = std::move(result)]()
                                  { applyPlaneSegmentationResult(pins, runLabels, result); },
                                  Qt::QueuedConnection); },
                          initialMessage,
                          {QString("Executable: %1").arg(executable)},
                          "Slice segmentation");
}

void ManualSeedSelector::applyPlaneSegmentationResult(const PlaneRunPins &pins, const std::set<int> &runLabels,
                                                      const planar::RunResult &result)
{
    if (!result.commandLine.isEmpty())
        appendSegmentationLog(QString("Command: %1").arg(result.commandLine));

    QString reason;
    QString details;
    QString summary;
    if (!result.success)
    {
        reason = QString("Slice segmentation failed: %1").arg(result.message.section('\n', 0, 0));
        details = result.message.section('\n', 1);
    }
    else
    {
        // Whatever happens here, the task must still be completed, or every later run queues behind it.
        try
        {
            reason = pastePlaneResult(pins, runLabels, result.labels, &summary);
        }
        catch (const std::exception &e)
        {
            reason = QString("Slice result could not be pasted: %1").arg(e.what());
        }
        catch (...)
        {
            reason = "Slice result could not be pasted: unknown error.";
        }
    }

    if (!reason.isEmpty())
    {
        // Before completing: completion may start the next queued task, which logs too.
        appendSegmentationLog(details);
        completeSegmentationTask(false, reason);
        emit planeSegmentationFinished(false, reason);
        return;
    }
    completeSegmentationTask(true, summary);
    emit planeSegmentationFinished(true, summary);
}

QString ManualSeedSelector::pastePlaneResult(const PlaneRunPins &pins, const std::set<int> &runLabels,
                                             const std::vector<int> &labels, QString *summary)
{
    const std::array<int, 3> dims{static_cast<int>(m_image.getSizeX()), static_cast<int>(m_image.getSizeY()),
                                  static_cast<int>(m_image.getSizeZ())};
    if (QString::fromStdString(m_path) != pins.imagePath || dims != pins.geometry.dims)
        return "Slice result discarded: the image changed during the run.";
    if (activeMaskPath() != pins.maskPath)
        return "Slice result discarded: the edited mask changed during the run.";

    // As the brush: read a mask that is only selected, and paint a blank one when there is none.
    if (activeMaskPending() && !ensureActiveMaskLoaded())
        return "Slice result discarded: the edited mask could not be read.";
    if (m_maskData.empty())
    {
        m_maskData.assign(std::size_t(dims[0]) * std::size_t(dims[1]) * std::size_t(dims[2]), 0);
        m_maskDimX = m_image.getSizeX();
        m_maskDimY = m_image.getSizeY();
        m_maskDimZ = m_image.getSizeZ();
    }
    if (m_maskDimX != m_image.getSizeX() || m_maskDimY != m_image.getSizeY() || m_maskDimZ != m_image.getSizeZ())
        return QString("Slice result discarded: the edited mask is %1 x %2 x %3 and the image %4 x %5 x %6.")
            .arg(m_maskDimX)
            .arg(m_maskDimY)
            .arg(m_maskDimZ)
            .arg(dims[0])
            .arg(dims[1])
            .arg(dims[2]);
    // The paste writes the buffer itself, so the plane is kept beforehand for the undo step.
    std::vector<std::size_t> planeIndices;
    std::vector<int> planeBefore;
    planeIndices.reserve(std::size_t(pins.geometry.width) * std::size_t(pins.geometry.height));
    for (int v = 0; v < pins.geometry.height; ++v)
        for (int u = 0; u < pins.geometry.width; ++u)
            planeIndices.push_back(planar::volumeIndex(pins.geometry, u, v));
    planeBefore.reserve(planeIndices.size());
    for (const std::size_t index : planeIndices)
        planeBefore.push_back(index < m_maskData.size() ? m_maskData[index] : 0);
    if (!planar::pastePlaneLabels(pins.geometry, labels, runLabels, m_maskData))
        return "Slice result discarded: the label plane does not fit the slice.";
    // The paste writes the buffer itself, so locked labels are put back afterwards.
    for (std::size_t i = 0; i < planeIndices.size(); ++i)
    {
        int &value = m_maskData[planeIndices[i]];
        if (!maskWriteAllowed(planeBefore[i], value, false))
            value = planeBefore[i];
    }
    const bool pasted = m_maskHistory.record(m_maskData, planeIndices, planeBefore, "Slice segmentation");
    updateMaskUndoControls();

    const std::set<int> written(labels.begin(), labels.end());
    QStringList writtenNames;
    for (int label : written)
    {
        if (label <= 0)
            continue;
        noteActiveMaskLabel(label);
        writtenNames << QString::number(label);
    }
    if (pasted)
        applyMaskLabelDelta(m_maskHistory.lastLabelDelta()); // the paste can clear a label from the whole mask
    m_mask3DDirty = true;
    setActiveMaskVisible();
    updateViews();

    *summary = QString("Segmented %1 slice %2: %3.")
                   .arg(planeName(pins.geometry.plane))
                   .arg(pins.geometry.index)
                   .arg(writtenNames.isEmpty() ? QString("no label")
                                               : QString("label(s) %1").arg(writtenNames.join(", ")));
    return QString();
}

void ManualSeedSelector::updateSliceLabels()
{
    const auto position = [](const QString &plane, const QSlider *slider)
    { return QString("%1: %2/%3").arg(plane).arg(slider->value()).arg(slider->maximum()); };
    m_axialLabel->setText(isPlanarImage() ? QString("Image") : position("Axial", m_axialSlider));
    m_sagittalLabel->setText(position("Sagittal", m_sagittalSlider));
    m_coronalLabel->setText(position("Coronal", m_coronalSlider));
}

// =============================================================================
// MASK LAYERS
//
// Two independent things: one mask is editable — the buffer in m_maskData,
// picked by clicking a row — and the masks drawn are those whose eye is open.
// Selecting a mask does not put it on screen; opening its eye does, and it
// stays there while other masks are selected and edited.
//
// m_maskLayers holds one entry per drawn mask, plus one for the mask being
// edited even while it is hidden, since that entry carries its colour rule.
// The entry for the editable mask holds no voxels of its own, so nothing is
// ever stored twice.
// =============================================================================

namespace
{
// Label -> RGB for one mask, resolved once per drawn slice. colorForLabel()
// builds a 256-entry palette on first use and the blend asks per voxel, so the
// lookup has to be an array read. Dense while the label values are small (a
// mask labels 1..N); a hash map catches the exotic ones.
class LabelColorTable
{
public:
    explicit LabelColorTable(const MaskLayer &layer)
        : m_layer(layer)
    {
        int maxLabel = 0;
        for (int label : layer.labels)
            maxLabel = std::max(maxLabel, label);
        if (maxLabel > 0 && maxLabel <= kDenseLimit)
            m_dense.assign(static_cast<size_t>(maxLabel) + 1, Entry{});
        for (int label : layer.labels)
            store(label, layer.colorForLabelValue(label));
    }

    /// RGB triple for @p label, resolving labels the mask gained since it was
    /// read (a freshly painted one) on the spot.
    const unsigned char *colorFor(int label)
    {
        if (label >= 0 && static_cast<size_t>(label) < m_dense.size() && m_dense[static_cast<size_t>(label)].valid)
            return m_dense[static_cast<size_t>(label)].rgb;
        auto it = m_sparse.find(label);
        if (it != m_sparse.end())
            return it->second.rgb;
        return store(label, m_layer.colorForLabelValue(label));
    }

private:
    struct Entry
    {
        unsigned char rgb[3] = {0, 0, 0};
        bool valid = false;
    };
    static constexpr int kDenseLimit = 4096;

    const unsigned char *store(int label, const QColor &color)
    {
        Entry entry;
        entry.rgb[0] = static_cast<unsigned char>(color.red());
        entry.rgb[1] = static_cast<unsigned char>(color.green());
        entry.rgb[2] = static_cast<unsigned char>(color.blue());
        entry.valid = true;
        if (label >= 0 && static_cast<size_t>(label) < m_dense.size())
        {
            m_dense[static_cast<size_t>(label)] = entry;
            return m_dense[static_cast<size_t>(label)].rgb;
        }
        return m_sparse.insert_or_assign(label, entry).first->second.rgb;
    }

    const MaskLayer &m_layer;
    std::vector<Entry> m_dense;
    std::unordered_map<int, Entry> m_sparse;
};

// Label value -> id in a merged volume, same dense/sparse trade-off.
class LabelIdMap
{
public:
    LabelIdMap(const std::vector<int> &labels, int &nextId)
    {
        int maxLabel = 0;
        for (int label : labels)
            maxLabel = std::max(maxLabel, label);
        if (maxLabel > 0 && maxLabel <= kDenseLimit)
            m_dense.assign(static_cast<size_t>(maxLabel) + 1, 0);
        for (int label : labels)
            assign(label, ++nextId);
    }

    /// 0 when the mask did not declare @p label, so the voxel is skipped.
    int idFor(int label) const
    {
        if (label >= 0 && static_cast<size_t>(label) < m_dense.size())
            return m_dense[static_cast<size_t>(label)];
        auto it = m_sparse.find(label);
        return (it != m_sparse.end()) ? it->second : 0;
    }

private:
    static constexpr int kDenseLimit = 4096;

    void assign(int label, int id)
    {
        if (label >= 0 && static_cast<size_t>(label) < m_dense.size())
            m_dense[static_cast<size_t>(label)] = id;
        else
            m_sparse[label] = id;
    }

    std::vector<int> m_dense;
    std::unordered_map<int, int> m_sparse;
};
} // namespace

MaskLayer *ManualSeedSelector::findMaskLayer(const QString &absolutePath)
{
    const QString key = QDir::cleanPath(absolutePath);
    if (key.isEmpty())
        return nullptr;
    for (MaskLayer &layer : m_maskLayers)
    {
        if (layer.path == key)
            return &layer;
    }
    return nullptr;
}

const MaskLayer *ManualSeedSelector::findMaskLayer(const QString &absolutePath) const
{
    return const_cast<ManualSeedSelector *>(this)->findMaskLayer(absolutePath);
}

MaskLayer *ManualSeedSelector::activeMaskStyle()
{
    if (m_loadedMaskPath.empty())
        return &m_unsavedMaskStyle;
    if (MaskLayer *layer = findMaskLayer(QString::fromStdString(m_loadedMaskPath)))
        return layer;
    return &m_unsavedMaskStyle;
}

const MaskLayer *ManualSeedSelector::activeMaskStyle() const
{
    return const_cast<ManualSeedSelector *>(this)->activeMaskStyle();
}

int ManualSeedSelector::nextFreeMaskColorSlot() const
{
    std::set<int> used;
    for (const MaskLayer &layer : m_maskLayers)
        used.insert(layer.colorSlot);
    if (m_unsavedMaskStyle.color.isValid())
        used.insert(m_unsavedMaskStyle.colorSlot);
    for (int slot = 0; slot < maskSlotCount(); ++slot)
    {
        if (used.find(slot) == used.end())
            return slot;
    }
    return static_cast<int>(m_maskLayers.size()) % maskSlotCount();
}

void ManualSeedSelector::adoptActiveMaskLayer(const QString &absolutePath)
{
    const QString key = QDir::cleanPath(absolutePath);
    if (key.isEmpty())
        return;

    MaskLayer *layer = findMaskLayer(key);
    if (!layer)
    {
        MaskLayer created;
        created.path = key;
        created.colorSlot = nextFreeMaskColorSlot();
        created.color = maskSlotColor(created.colorSlot);
        m_maskLayers.push_back(std::move(created));
        layer = &m_maskLayers.back();
    }

    // The editable buffer owns the voxels from here on; a copy the layer was
    // holding (it was already drawn before being clicked) would only go stale.
    // Labels are left to rebuildMaskLabelFilter(), the one place that syncs
    // them, so the buffer is not scanned twice per load.
    layer->volume = MaskVolume();
    layer->history = MaskEditHistory();
    m_unsavedMaskStyle = MaskLayer(); // the buffer belongs to a file again
}

void ManualSeedSelector::releaseActiveMaskLayer()
{
    if (m_loadedMaskPath.empty())
        return;
    const QString key = QDir::cleanPath(QString::fromStdString(m_loadedMaskPath));
    for (auto it = m_maskLayers.begin(); it != m_maskLayers.end(); ++it)
    {
        if (it->path != key)
            continue;
        if (!it->visible)
        {
            // Hidden: nothing to keep, and the style is rebuilt on reload.
            m_maskLayers.erase(it);
            m_maskHistory.reset(true);
            return;
        }
        // Drawn: the layer takes the voxels over, and stays on screen while the
        // buffer goes to whichever mask is loaded next. They move rather than
        // copy — a thorax mask is hundreds of MB — so the buffer is left empty
        // here and every caller assigns or clears it straight after.
        it->volume.data = std::move(m_maskData);
        m_maskData.clear();
        m_maskHistory.commit();
        it->history = std::move(m_maskHistory);
        m_maskHistory = MaskEditHistory();
        it->volume.dimX = m_maskDimX;
        it->volume.dimY = m_maskDimY;
        it->volume.dimZ = m_maskDimZ;
        it->volume.spacingX = m_maskSpacingX;
        it->volume.spacingY = m_maskSpacingY;
        it->volume.spacingZ = m_maskSpacingZ;
        it->labels = it->volume.distinctLabels();
        return;
    }
}

void ManualSeedSelector::dropMaskLayer(const QString &absolutePath)
{
    const QString key = QDir::cleanPath(absolutePath);
    if (key.isEmpty())
        return;
    m_maskLayers.erase(std::remove_if(m_maskLayers.begin(), m_maskLayers.end(),
                                      [&key](const MaskLayer &layer)
                                      { return layer.path == key; }),
                       m_maskLayers.end());
}

void ManualSeedSelector::clearMaskLayers()
{
    m_maskLayers.clear();
}

void ManualSeedSelector::clearImageOverlays()
{
    clearMaskLayers();
    m_unsavedMaskStyle = MaskLayer();
    m_loadedMaskPath.clear();
    m_pendingActiveMaskPath.clear();
    m_maskData.clear();
    m_maskHistory.reset(true);
    m_maskDimX = 0;
    m_maskDimY = 0;
    m_maskDimZ = 0;
    m_seeds.clear();
    m_seedSliceIndex.invalidate();
    m_seedSourcePath.clear();
    m_mask3DDirty = true;
    clearRulerMeasurements();
    m_locatedPoint = LocatedPoint{};
}

void ManualSeedSelector::showNoImage()
{
    m_currentImageIndex = -1;
    m_image = NiftiImage();
    m_path.clear();
    // The image's own mask rows went with it, so nothing it drew may stay on screen.
    clearImageOverlays();
    m_maskSpacingX = 1.0;
    m_maskSpacingY = 1.0;
    m_maskSpacingZ = 1.0;

    m_axialSlider->setRange(0, 0);
    m_sagittalSlider->setRange(0, 0);
    m_coronalSlider->setRange(0, 0);

    m_axialView->setImage(QImage());
    m_sagittalView->setImage(QImage());
    m_coronalView->setImage(QImage());

    updateMaskSeedLists();
    applySliceLayout();
    updateViews();
}

MaskVisibility ManualSeedSelector::maskVisibilityForPath(const QString &absolutePath) const
{
    const MaskLayer *layer = findMaskLayer(absolutePath);
    if (!layer)
        return MaskVisibility::Hidden;
    return layer->visible ? MaskVisibility::Visible : MaskVisibility::Hidden;
}

bool ManualSeedSelector::maskVolumeCoregisters(const MaskVolume &volume, QString *reason) const
{
    // Overlays map depth only, so X/Y have to agree with whatever grid the
    // window is already drawing on: the image if there is one, else the mask
    // that established the grid.
    unsigned int refX = m_image.getSizeX();
    unsigned int refY = m_image.getSizeY();
    if (refX == 0 || refY == 0)
    {
        refX = m_maskDimX;
        refY = m_maskDimY;
    }
    if (refX == 0 || refY == 0)
    {
        for (const MaskLayer &layer : m_maskLayers)
        {
            if (layer.volume.isValid())
            {
                refX = layer.volume.dimX;
                refY = layer.volume.dimY;
                break;
            }
        }
    }
    if (refX == 0 || refY == 0)
        return true; // nothing on screen yet: this mask sets the grid

    if (volume.dimX == refX && volume.dimY == refY)
        return true;

    if (reason)
    {
        *reason = QString("Mask dimensions (%1 x %2 x %3) do not match the current grid (%4 x %5). "
                          "Overlay requires matching X/Y dimensions.")
                      .arg(volume.dimX)
                      .arg(volume.dimY)
                      .arg(volume.dimZ)
                      .arg(refX)
                      .arg(refY);
    }
    return false;
}

bool ManualSeedSelector::confirmMaskLayerMemory(std::size_t additionalVoxels)
{
    // Every drawn mask is a full label volume; a thorax CT is ~100M voxels, so
    // a handful of eyes adds up fast enough to be worth a question.
    constexpr std::size_t kBytesPerVoxel = sizeof(int);
    constexpr std::size_t kWarnBytes = std::size_t(1536) * 1024 * 1024;

    std::size_t bytes = additionalVoxels * kBytesPerVoxel;
    for (const MaskLayer &layer : m_maskLayers)
        bytes += layer.volume.data.size() * kBytesPerVoxel;
    if (bytes <= kWarnBytes)
        return true;

    const double gib = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    return QMessageBox::question(this,
                                 "Show Mask",
                                 QString("Showing this mask brings the masks held for display to about %1 GiB.\n\n"
                                         "Continue?")
                                     .arg(gib, 0, 'f', 1),
                                 QMessageBox::Yes | QMessageBox::No,
                                 QMessageBox::No) == QMessageBox::Yes;
}

void ManualSeedSelector::toggleMaskVisible(const QString &absolutePath)
{
    const QString key = QDir::cleanPath(QFileInfo(absolutePath.trimmed()).absoluteFilePath());
    if (key.isEmpty())
        return;

    const QString activeKey = m_loadedMaskPath.empty()
                                  ? QString()
                                  : QDir::cleanPath(QString::fromStdString(m_loadedMaskPath));
    const QString name = QFileInfo(key).fileName();

    if (MaskLayer *layer = findMaskLayer(key))
    {
        if (key == activeKey)
        {
            // The edited mask keeps its entry either way — it carries the
            // colour rule — and its voxels are the buffer, not the layer.
            // Showing it goes through setActiveMaskVisible() because that is
            // what pays off a read the selection deferred.
            const bool wasVisible = layer->visible;
            if (wasVisible)
                layer->visible = false;
            else if (!setActiveMaskVisible())
                return;
            if (m_statusLabel)
                m_statusLabel->setText(wasVisible ? QString("Hidden mask: %1").arg(name)
                                                  : QString("Showing mask: %1").arg(name));
        }
        else
        {
            dropMaskLayer(key); // closing the eye is what frees the volume
            if (m_statusLabel)
                m_statusLabel->setText(QString("Hidden mask: %1").arg(name));
        }
    }
    else
    {
        MaskVolume volume;
        QString error;
        if (!readMaskVolume(key.toStdString(), numpyOptionsForMask(), volume, &error))
        {
            QMessageBox::critical(this, "Show Mask", error.isEmpty() ? QString("Failed to read %1").arg(key) : error);
            return;
        }

        QString reason;
        if (!maskVolumeCoregisters(volume, &reason))
        {
            QMessageBox::warning(this, "Show Mask", reason);
            return;
        }

        if (!confirmMaskLayerMemory(volume.voxelCount()))
            return;

        MaskLayer created;
        created.path = key;
        created.labels = volume.distinctLabels();
        created.volume = std::move(volume);
        created.colorSlot = nextFreeMaskColorSlot();
        created.color = maskSlotColor(created.colorSlot);
        created.visible = true;
        m_maskLayers.push_back(std::move(created));

        if (!m_enable3DView && m_show3DCheck && !m_show3DCheck->isChecked() && !hasImage())
        {
            // Mask-only mode: without the render window there is nothing to look at.
            QSignalBlocker blocker(m_show3DCheck);
            m_show3DCheck->setChecked(true);
            m_enable3DView = true;
            if (m_mask3DView)
                m_mask3DView->setMaskVisible(true);
        }

        if (m_statusLabel)
            m_statusLabel->setText(QString("Showing mask: %1").arg(name));
    }

    m_mask3DDirty = true;
    updateMaskSeedLists();
    updateViews();
}

bool ManualSeedSelector::selectActiveMask(const QString &absolutePath)
{
    const QString key = QDir::cleanPath(QFileInfo(absolutePath.trimmed()).absoluteFilePath());
    if (key.isEmpty() || key.toStdString() == m_loadedMaskPath)
    {
        switchActiveMask(absolutePath);
        return true;
    }
    MaskEditLoss loss;
    loss.releasesEdited = true;
    if (!confirmMaskEditLoss(QString("Editing %1").arg(QFileInfo(key).fileName()), loss))
        return false;
    switchActiveMask(absolutePath);
    return true;
}

void ManualSeedSelector::switchActiveMask(const QString &absolutePath)
{
    const QString key = QDir::cleanPath(QFileInfo(absolutePath.trimmed()).absoluteFilePath());
    if (key.isEmpty())
        return;
    if (!m_pendingActiveMaskPath.empty() && key.toStdString() == m_pendingActiveMaskPath)
        return; // already the pending choice
    if (m_pendingActiveMaskPath.empty() && key.toStdString() == m_loadedMaskPath)
        return; // already the editable one, and read

    releaseActiveMaskLayer();

    MaskLayer *layer = findMaskLayer(key);
    if (layer && layer->volume.isValid())
    {
        // Already on screen: the layer hands its voxels over instead of the
        // file being read a second time. adoptActiveMaskLayer() empties the
        // layer, which is what keeps the two from holding the same volume.
        m_maskDimX = layer->volume.dimX;
        m_maskDimY = layer->volume.dimY;
        m_maskDimZ = layer->volume.dimZ;
        if (hasImage())
        {
            m_maskSpacingX = m_image.getSpacingX();
            m_maskSpacingY = m_image.getSpacingY();
            m_maskSpacingZ = m_image.getSpacingZ();
        }
        else
        {
            m_maskSpacingX = layer->volume.spacingX;
            m_maskSpacingY = layer->volume.spacingY;
            m_maskSpacingZ = layer->volume.spacingZ;
        }
        m_maskData = std::move(layer->volume.data);
        m_maskHistory = std::move(layer->history);
        m_pendingActiveMaskPath.clear();
    }
    else
    {
        // Nothing needs these voxels yet: reading them here is what made
        // picking a mask out of the list stall the window.
        m_maskData.clear();
        m_maskHistory.reset(true);
        m_maskDimX = 0;
        m_maskDimY = 0;
        m_maskDimZ = 0;
        m_pendingActiveMaskPath = key.toStdString();
    }

    m_loadedMaskPath = key.toStdString();
    adoptActiveMaskLayer(key);
    m_mask3DDirty = true;
    rebuildMaskLabelFilter();
}

bool ManualSeedSelector::ensureActiveMaskLoaded()
{
    if (m_pendingActiveMaskPath.empty())
        return !m_maskData.empty();

    // One attempt: a file that cannot be read must not be retried by every
    // operation that touches the buffer.
    const std::string path = m_pendingActiveMaskPath;
    m_pendingActiveMaskPath.clear();

    // The read drops and recreates this mask's layer, so carry the colour over
    // — it may have been set by hand while the mask was only selected.
    MaskColorMode colorMode = MaskColorMode::Auto;
    QColor color;
    int colorSlot = 0;
    if (const MaskLayer *style = activeMaskStyle(); style && !style->path.isEmpty())
    {
        colorMode = style->colorMode;
        color = style->color;
        colorSlot = style->colorSlot;
    }

    if (m_statusLabel)
    {
        m_statusLabel->setText(QString("Reading mask: %1").arg(QFileInfo(QString::fromStdString(path)).fileName()));
        m_statusLabel->repaint();
    }
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const bool ok = loadMaskFromFile(path);
    QApplication::restoreOverrideCursor();

    if (ok)
    {
        if (MaskLayer *style = activeMaskStyle(); style && !style->path.isEmpty())
        {
            style->colorMode = colorMode;
            if (color.isValid())
            {
                style->color = color;
                style->colorSlot = colorSlot;
            }
        }
    }
    return ok && !m_maskData.empty();
}

const std::vector<int> &ManualSeedSelector::activeMaskLabels()
{
    if (activeMaskPending())
        ensureActiveMaskLoaded();
    return m_maskData;
}

bool ManualSeedSelector::setActiveMaskVisible()
{
    MaskLayer *style = activeMaskStyle();
    if (!style)
        return false;
    if (style->path.isEmpty())
        return true; // a buffer with no file has no row and no eye; always drawn

    // Showing it is the moment its voxels are finally needed.
    if (activeMaskPending() && !ensureActiveMaskLoaded())
        return false;
    style = activeMaskStyle(); // the read rebuilt the entry
    if (!style)
        return false;
    if (style->visible)
        return true;

    style->visible = true;
    m_mask3DDirty = true;
    updateMaskSeedLists();
    return true;
}

void ManualSeedSelector::noteActiveMaskLabel(int label)
{
    if (label == 0)
        return;
    MaskLayer *style = activeMaskStyle();
    if (!style)
        return;
    // Keeps the Auto colour rule honest: a mask stops being single-label the
    // moment a second label is painted into it.
    auto it = std::lower_bound(style->labels.begin(), style->labels.end(), label);
    if (it == style->labels.end() || *it != label)
        style->labels.insert(it, label);
}

ManualSeedSelector::MaskMenuActions ManualSeedSelector::appendMaskLayerMenuActions(QMenu &menu, const QString &absolutePath)
{
    MaskMenuActions actions;
    const QString key = QDir::cleanPath(absolutePath);
    if (key.isEmpty())
        return actions;

    const MaskLayer *layer = findMaskLayer(key);
    const bool visible = (layer && layer->visible);
    actions.pin = menu.addAction(visible ? "Hide" : "Show");

    if (layer)
    {
        QMenu *colorMenu = menu.addMenu("Colour");
        actions.colorAuto = colorMenu->addAction("Auto");
        actions.colorPerMask = colorMenu->addAction("One colour for this mask");
        actions.colorPerLabel = colorMenu->addAction("One colour per label");
        for (QAction *action : {actions.colorAuto, actions.colorPerMask, actions.colorPerLabel})
            action->setCheckable(true);
        actions.colorAuto->setChecked(layer->colorMode == MaskColorMode::Auto);
        actions.colorPerMask->setChecked(layer->colorMode == MaskColorMode::PerMask);
        actions.colorPerLabel->setChecked(layer->colorMode == MaskColorMode::PerLabel);
        colorMenu->addSeparator();
        actions.pickColor = colorMenu->addAction("Set mask colour...");
        // A mask drawn in the label palette has no single colour to set.
        actions.pickColor->setEnabled(!layer->usesLabelPalette());
    }

    menu.addSeparator();
    return actions;
}

bool ManualSeedSelector::applyMaskLayerMenuAction(const MaskMenuActions &actions,
                                                  QAction *selected,
                                                  const QString &absolutePath)
{
    if (!selected)
        return false;

    if (selected == actions.pin)
    {
        toggleMaskVisible(absolutePath);
        return true;
    }

    MaskLayer *layer = findMaskLayer(absolutePath);
    if (!layer)
        return false;

    if (selected == actions.colorAuto || selected == actions.colorPerMask || selected == actions.colorPerLabel)
    {
        layer->colorMode = (selected == actions.colorPerMask)    ? MaskColorMode::PerMask
                           : (selected == actions.colorPerLabel) ? MaskColorMode::PerLabel
                                                                 : MaskColorMode::Auto;
    }
    else if (selected == actions.pickColor)
    {
        const QColor picked = QColorDialog::getColor(layer->color.isValid() ? layer->color : maskSlotColor(layer->colorSlot),
                                                     this,
                                                     "Mask Colour");
        if (!picked.isValid())
            return true;
        layer->color = picked;
    }
    else
    {
        return false;
    }

    m_mask3DDirty = true;
    updateMaskSeedLists();
    updateViews();
    return true;
}

std::vector<ManualSeedSelector::MaskRenderItem> ManualSeedSelector::visibleMaskRenderItems() const
{
    std::vector<MaskRenderItem> items;
    items.reserve(m_maskLayers.size());

    const QString activeKey = m_loadedMaskPath.empty()
                                  ? QString()
                                  : QDir::cleanPath(QString::fromStdString(m_loadedMaskPath));
    // A style with no path belongs to a buffer that came from no file — a mask
    // painted from scratch, or the anatomy masks merged on load.
    const MaskLayer *activeStyle = activeMaskStyle();

    for (const MaskLayer &layer : m_maskLayers)
    {
        if (!activeKey.isEmpty() && layer.path == activeKey)
            continue; // drawn last, on top of the others
        if (!layer.visible || !layer.volume.isValid())
            continue;
        MaskRenderItem item;
        item.data = &layer.volume.data;
        item.dimX = layer.volume.dimX;
        item.dimY = layer.volume.dimY;
        item.dimZ = layer.volume.dimZ;
        item.style = &layer;
        items.push_back(item);
    }

    const size_t expectedActiveTotal = size_t(m_maskDimX) * size_t(m_maskDimY) * size_t(m_maskDimZ);
    const bool activeBufferValid = (!m_maskData.empty() && expectedActiveTotal > 0 &&
                                    m_maskData.size() == expectedActiveTotal);
    // Selecting a mask does not draw it: the edited mask is on screen only when
    // its own eye is open. A buffer with no file has no row to hold an eye, so
    // it is drawn whenever it holds voxels — otherwise painting a new mask
    // would show nothing.
    const bool activeDrawn = activeStyle && (activeStyle->path.isEmpty() || activeStyle->visible);
    if (activeDrawn && activeBufferValid)
    {
        MaskRenderItem item;
        item.data = &m_maskData;
        item.dimX = m_maskDimX;
        item.dimY = m_maskDimY;
        item.dimZ = m_maskDimZ;
        item.style = activeStyle;
        item.active = true;
        items.push_back(item);
    }
    return items;
}

void ManualSeedSelector::blendMaskOverlays(std::vector<unsigned char> &rgb,
                                           SlicePlane plane,
                                           int sliceIndex) const
{
    const unsigned int sizeX = m_image.getSizeX();
    const unsigned int sizeY = m_image.getSizeY();
    const unsigned int sizeZ = m_image.getSizeZ();
    if (sizeX == 0 || sizeY == 0 || sizeZ == 0 || sliceIndex < 0)
        return;

    const std::vector<MaskRenderItem> items = visibleMaskRenderItems();
    if (items.empty())
        return;

    // Which image axes span the slice buffer, and which one the slider indexes.
    unsigned int outW = 0;
    unsigned int outH = 0;
    unsigned int sliceLimit = 0;
    switch (plane)
    {
    case SlicePlane::Axial:
        outW = sizeX;
        outH = sizeY;
        sliceLimit = sizeZ;
        break;
    case SlicePlane::Sagittal:
        outW = sizeY;
        outH = sizeZ;
        sliceLimit = sizeX;
        break;
    case SlicePlane::Coronal:
        outW = sizeX;
        outH = sizeZ;
        sliceLimit = sizeY;
        break;
    }
    if (static_cast<unsigned int>(sliceIndex) >= sliceLimit)
        return;
    if (rgb.size() < size_t(outW) * size_t(outH) * 3)
        return;

    const float opacity = std::max(0.0f, std::min(1.0f, m_maskOpacity));
    const float inverse = 1.0f - opacity;
    // The nnU-Net ignore label is drawn as diagonal stripes, two voxels on and two off, so it
    // reads as "not trained on" rather than as a structure; -1 when the names give none.
    const int ignoreLabel = m_labelTable.ignoreValue();
    constexpr unsigned kHatchPeriod = 4;
    constexpr unsigned kHatchOn = 2;
    // Outlines: a voxel is drawn only where one of its four in-slice neighbours holds another
    // label (or lies outside the slice), and then at full strength, since a line is thin.
    const bool outline = m_maskOutlineOnly;

    for (const MaskRenderItem &item : items)
    {
        if (item.dimX != sizeX || item.dimY != sizeY || item.dimZ == 0 || !item.style)
            continue; // cannot be co-registered with what is on screen

        LabelColorTable colors(*item.style);
        const int *data = item.data->data();
        const size_t maskPlane = size_t(item.dimX) * size_t(item.dimY);
        const bool filterLabels = item.active;

        // Every row of the slice is one run through the mask, `uStride` voxels
        // apart; only its start depends on the plane, and the depth mapping is
        // per row at most (axial: once).
        const size_t uStride = (plane == SlicePlane::Sagittal) ? size_t(item.dimX) : 1;
        const size_t axialPlaneOffset =
            (plane == SlicePlane::Axial)
                ? size_t(mapDepthIndex(static_cast<unsigned int>(sliceIndex), sizeZ, item.dimZ)) * maskPlane
                : 0;
        auto rowStart = [&](unsigned int v) -> size_t
        {
            switch (plane)
            {
            case SlicePlane::Axial:
                return axialPlaneOffset + size_t(v) * item.dimX;
            case SlicePlane::Sagittal:
                return size_t(sliceIndex) + size_t(mapDepthIndex(v, sizeZ, item.dimZ)) * maskPlane;
            case SlicePlane::Coronal:
            default:
                return size_t(sliceIndex) * item.dimX + size_t(mapDepthIndex(v, sizeZ, item.dimZ)) * maskPlane;
            }
        };

        for (unsigned int v = 0; v < outH; ++v)
        {
            const int *row = data + rowStart(v);
            const int *above = v > 0 ? data + rowStart(v - 1) : nullptr;
            const int *below = v + 1 < outH ? data + rowStart(v + 1) : nullptr;
            unsigned char *pix = rgb.data() + size_t(v) * outW * 3;
            for (unsigned int u = 0; u < outW; ++u, pix += 3)
            {
                const int label = row[size_t(u) * uStride];
                if (label == 0)
                    continue;
                if (filterLabels && !maskLabelVisible(label))
                    continue;
                if (outline)
                {
                    const bool edge = u == 0 || u + 1 == outW || !above || !below ||
                                      row[size_t(u - 1) * uStride] != label ||
                                      row[size_t(u + 1) * uStride] != label ||
                                      above[size_t(u) * uStride] != label || below[size_t(u) * uStride] != label;
                    if (!edge)
                        continue;
                    const unsigned char *color = colors.colorFor(label);
                    for (int c = 0; c < 3; ++c)
                        pix[c] = color[c];
                    continue;
                }
                if (label == ignoreLabel && (u + v) % kHatchPeriod >= kHatchOn)
                    continue;

                const unsigned char *color = colors.colorFor(label);
                for (int c = 0; c < 3; ++c)
                    pix[c] = static_cast<unsigned char>(opacity * color[c] + inverse * pix[c]);
            }
        }
    }
}

void ManualSeedSelector::update3DMaskView()
{
    if (!m_mask3DView)
        return;
    m_mask3DView->setVoxelSpacing(m_maskSpacingX, m_maskSpacingY, m_maskSpacingZ);
    const unsigned int sx = m_image.getSizeX();
    const unsigned int sy = m_image.getSizeY();
    const unsigned int sz = m_image.getSizeZ();
    const bool hasImageVolume = (sx > 0 && sy > 0 && sz > 0);

    // Every label goes into the volume, the unticked ones too: the view hides their shells, so
    // ticking Show again needs no rebuild.
    m_mask3DActiveIds = Mask3DIds::Absent;
    m_mask3DActiveIdMap.clear();
    const std::vector<MaskRenderItem> items = visibleMaskRenderItems();
    if (items.empty())
    {
        m_mask3DView->clearMask();
    }
    else
    {
        // The surface is contoured from one volume, so several masks have to be
        // merged into one first. Grid: the image when there is one, otherwise
        // the first mask's own (mask-only mode).
        const unsigned int targetX = hasImageVolume ? sx : items.front().dimX;
        const unsigned int targetY = hasImageVolume ? sy : items.front().dimY;
        const unsigned int targetZ = hasImageVolume ? sz : items.front().dimZ;
        const double targetSpacingX = hasImageVolume ? m_image.getSpacingX() : m_maskSpacingX;
        const double targetSpacingY = hasImageVolume ? m_image.getSpacingY() : m_maskSpacingY;
        const double targetSpacingZ = hasImageVolume ? m_image.getSpacingZ() : m_maskSpacingZ;

        // A single mask keeps its own label values: the 3D panel's label picker
        // and any colour chosen in it then still refer to the mask's own labels.
        const bool mergeLabels = (items.size() > 1);
        const MaskRenderItem &first = items.front();
        const bool passThrough = (!mergeLabels &&
                                  first.dimX == targetX && first.dimY == targetY && first.dimZ == targetZ);

        if (passThrough)
        {
            if (first.active)
                m_mask3DActiveIds = Mask3DIds::Same;
            // The segment map's label values are segment indices: name them.
            std::map<int, QString> segmentNames;
            if (first.style)
                for (int label : first.style->labels)
                {
                    const QString name = solverSegmentName(first.style->path, label);
                    if (!name.isEmpty())
                        segmentNames[label] = name;
                }
            m_mask3DView->setMaskData(*first.data, targetX, targetY, targetZ,
                                      targetSpacingX, targetSpacingY, targetSpacingZ,
                                      nullptr, segmentNames.empty() ? nullptr : &segmentNames);
        }
        else
        {
            std::vector<int> merged(size_t(targetX) * size_t(targetY) * size_t(targetZ), 0);
            std::map<int, QColor> mergedColors;
            std::map<int, QString> mergedNames;
            int nextId = 0;
            bool anyVoxel = false;

            for (const MaskRenderItem &item : items)
            {
                if (item.dimX != targetX || item.dimY != targetY || item.dimZ == 0 || !item.style)
                    continue;

                LabelIdMap ids(item.style->labels, nextId);
                if (item.active)
                {
                    m_mask3DActiveIds = mergeLabels ? Mask3DIds::Merged : Mask3DIds::Same;
                    if (mergeLabels)
                        for (int label : item.style->labels)
                            m_mask3DActiveIdMap[label] = ids.idFor(label);
                }
                if (mergeLabels)
                {
                    const QString name = displayNameForPath(item.style->path, QFileInfo(item.style->path).fileName());
                    const bool manyLabels = (item.style->labels.size() > 1);
                    for (int label : item.style->labels)
                    {
                        const int id = ids.idFor(label);
                        mergedColors[id] = item.style->colorForLabelValue(label);
                        const QString segment = solverSegmentName(item.style->path, label);
                        mergedNames[id] = !segment.isEmpty() ? QString("%1: %2").arg(name, segment)
                                          : manyLabels     ? QString("%1: %2").arg(name).arg(label)
                                                           : name;
                    }
                }

                const std::vector<int> &data = *item.data;
                const size_t sourcePlane = size_t(item.dimX) * size_t(item.dimY);
                const size_t targetPlane = size_t(targetX) * size_t(targetY);
                for (unsigned int z = 0; z < targetZ; ++z)
                {
                    const size_t srcOffset = size_t(mapDepthIndex(z, targetZ, item.dimZ)) * sourcePlane;
                    const size_t dstOffset = size_t(z) * targetPlane;
                    for (size_t i = 0; i < targetPlane; ++i)
                    {
                        const int label = data[srcOffset + i];
                        if (label == 0)
                            continue;
                        const int id = mergeLabels ? ids.idFor(label) : label;
                        if (id == 0)
                            continue;
                        merged[dstOffset + i] = id;
                        anyVoxel = true;
                    }
                }
            }

            if (!anyVoxel)
            {
                m_mask3DView->clearMask();
            }
            else
            {
                m_mask3DView->setMaskData(std::move(merged), targetX, targetY, targetZ,
                                          targetSpacingX, targetSpacingY, targetSpacingZ,
                                          mergeLabels ? &mergedColors : nullptr,
                                          mergeLabels ? &mergedNames : nullptr);
            }
        }
    }

    apply3DLabelVisibility();
    update3DSeedData();
}

void ManualSeedSelector::apply3DLabelVisibility()
{
    if (!m_mask3DView)
        return;
    std::set<int> hidden;
    if (m_mask3DActiveIds != Mask3DIds::Absent)
        for (const auto &entry : m_maskLabelVisibility)
        {
            if (entry.second || entry.first <= 0)
                continue;
            if (m_mask3DActiveIds == Mask3DIds::Same)
            {
                hidden.insert(entry.first);
                continue;
            }
            const auto id = m_mask3DActiveIdMap.find(entry.first);
            if (id != m_mask3DActiveIdMap.end() && id->second > 0)
                hidden.insert(id->second);
        }
    m_mask3DView->setHiddenLabels(hidden);
}

// Runs on every slice step; rebuilding and comparing a million-seed list there cost the step
// the whole list even with the filter showing a fraction of it.
void ManualSeedSelector::update3DSeedData()
{
    if (!m_mask3DView)
        return;
    m_seedSliceIndex.sync(m_seeds);
    if (m_3DSeedRevision == m_seedSliceIndex.revision() && m_3DSeedFilter == m_seedTypeFilter)
        return;
    std::vector<SeedRenderData> seedRenderData;
    seedRenderData.reserve(m_seeds.size());
    for (size_t i = 0; i < m_seeds.size(); ++i)
    {
        const Seed &s = m_seeds[i];
        if (!seedPassesTypeFilter(s))
            continue;
        SeedRenderData d;
        d.x = s.x;
        d.y = s.y;
        d.z = s.z;
        d.label = s.label;
        d.seedIndex = static_cast<int>(i);
        seedRenderData.push_back(d);
    }
    m_mask3DView->setSeedData(seedRenderData);
    m_3DSeedRevision = m_seedSliceIndex.revision();
    m_3DSeedFilter = m_seedTypeFilter;
}

// =============================================================================
// MASK OPERATIONS
// =============================================================================

void ManualSeedSelector::setMaskMode(int mode)
{
    m_maskMode = mode;
    // Painting into a mask nobody can see is a trap, so picking up the brush
    // opens the edited mask's eye.
    if (mode != 0)
        setActiveMaskVisible();
    // Painting the mask and placing seeds both want the left button, so turning
    // one on turns the other off rather than letting them fight over the click.
    if (mode != 0 && m_seedMode != 0)
    {
        m_seedMode = 0;
        if (m_btnSeedOff)
        {
            QSignalBlocker blocker(m_btnSeedOff);
            m_btnSeedOff->setChecked(true);
        }
    }
    syncActiveTool();
}

void ManualSeedSelector::setSeedMode(int mode)
{
    m_seedMode = mode;
    if (mode != 0 && m_maskMode != 0)
    {
        m_maskMode = 0;
        if (m_btnMaskOff)
        {
            QSignalBlocker blocker(m_btnMaskOff);
            m_btnMaskOff->setChecked(true);
        }
    }
    syncActiveTool();
}

void ManualSeedSelector::syncActiveTool()
{
    // The active tool is not chosen anywhere; it is read back off the two
    // Drawing Mode rows, which are the only place the choice is expressed.
    setActiveTool(m_maskMode != 0   ? InteractionTool::Mask
                  : m_seedMode != 0 ? InteractionTool::Seeds
                                    : InteractionTool::Navigate);
}

void ManualSeedSelector::cleanMask()
{
    // A buffer that fits the image is cleared in place, as one undo step; that needs its
    // voxels, so a selected mask is read first.
    if (activeMaskPending())
        ensureActiveMaskLoaded();
    if (!m_maskData.empty() && m_maskDimX == m_image.getSizeX() && m_maskDimY == m_image.getSizeY())
    {
        m_maskHistory.begin("Clear");
        for (std::size_t i = 0; i < m_maskData.size(); ++i)
        {
            if (m_maskData[i] != 0 && maskWriteAllowed(m_maskData[i], 0, false))
                m_maskHistory.write(m_maskData, i, 0);
        }
        if (m_maskHistory.commit())
            applyMaskLabelDelta(m_maskHistory.lastLabelDelta());
        m_mask3DDirty = true;
        updateMaskUndoControls();
        return;
    }

    // Nothing to clear, or a buffer the brush cannot paint (another grid): start a blank one.
    m_pendingActiveMaskPath.clear();
    m_maskData.clear();
    m_maskHistory.reset(true);
    m_maskDimX = m_image.getSizeX();
    m_maskDimY = m_image.getSizeY();
    m_maskDimZ = m_image.getSizeZ();
    m_maskSpacingX = m_image.getSpacingX();
    m_maskSpacingY = m_image.getSpacingY();
    m_maskSpacingZ = m_image.getSpacingZ();
    m_mask3DDirty = true;
    rebuildMaskLabelFilter();
}

bool ManualSeedSelector::maskLabelVisible(int label) const
{
    if (label == 0)
        return false; // background is never part of the overlay
    auto it = m_maskLabelVisibility.find(label);
    return (it == m_maskLabelVisibility.end()) ? true : it->second;
}

void ManualSeedSelector::setAllMaskLabelsVisible(bool visible)
{
    for (auto &entry : m_maskLabelVisibility)
        entry.second = visible;
    refreshLabelPanel(); // refresh checkbox states to match
    apply3DLabelVisibility();
    updateViews();
}

void ManualSeedSelector::rebuildMaskLabelFilter()
{
    // The one full scan of the buffer's labels; edits after it arrive as deltas.
    m_labelCounts.clear();
    std::vector<long long> small(1024, 0); // direct counts for the usual label range
    for (const int v : m_maskData)
    {
        if (v == 0)
            continue;
        if (v > 0 && v < static_cast<int>(small.size()))
            ++small[static_cast<size_t>(v)];
        else
            ++m_labelCounts[v];
    }
    for (size_t v = 1; v < small.size(); ++v)
        if (small[v] > 0)
            m_labelCounts[static_cast<int>(v)] = small[v];
    refreshLabelPanel();
}

void ManualSeedSelector::applyMaskLabelDelta(const std::unordered_map<int, long long> &delta)
{
    for (const auto &[label, change] : delta)
    {
        if (label == 0 || change == 0)
            continue;
        long long &count = m_labelCounts[label];
        count += change;
        if (count <= 0)
            m_labelCounts.erase(label);
    }
    refreshLabelPanel();
}

QString ManualSeedSelector::labelDisplayName(int value) const
{
    const QString name = m_labelTable.nameFor(value);
    return name.isEmpty() ? QString("Label %1").arg(value) : QString("%1 %2").arg(value).arg(name);
}

void ManualSeedSelector::refreshLabelPanel()
{
    std::vector<int> present;
    present.reserve(m_labelCounts.size());
    for (const auto &[label, count] : m_labelCounts)
        if (count > 0)
            present.push_back(label);

    // The style record of whatever is in the editable buffer follows those
    // labels: the Auto colour rule reads how many there are.
    if (MaskLayer *style = activeMaskStyle())
    {
        style->labels = present;
        if (!style->color.isValid())
        {
            style->colorSlot = nextFreeMaskColorSlot();
            style->color = maskSlotColor(style->colorSlot);
        }
    }

    std::set<int> rows(present.begin(), present.end());
    for (const LabelTable::Entry &entry : m_labelTable.entries())
        rows.insert(entry.value);

    // Keep visibility for labels that persist; new labels default visible.
    std::map<int, bool> visibility;
    for (int label : rows)
    {
        auto it = m_maskLabelVisibility.find(label);
        visibility[label] = (it == m_maskLabelVisibility.end()) ? true : it->second;
    }
    m_maskLabelVisibility.swap(visibility);

    if (!m_labelTree)
        return;
    QSignalBlocker blocker(m_labelTree);
    bool sameRows = rows.size() == m_labelRows.size();
    for (auto it = m_labelRows.begin(); sameRows && it != m_labelRows.end(); ++it)
        sameRows = rows.count(it->first) > 0;
    if (!sameRows)
    {
        m_labelTree->clear();
        m_labelRows.clear();
        for (int label : rows)
        {
            auto *item = new QTreeWidgetItem(m_labelTree);
            item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            item->setData(kLabelValueColumn, Qt::UserRole, label);
            QPixmap swatch(12, 12);
            swatch.fill(colorForLabel(label));
            item->setIcon(kLabelValueColumn, QIcon(swatch));
            item->setText(kLabelValueColumn, QString::number(label));
            item->setText(kLabelNameColumn, m_labelTable.nameFor(label));
            if (label == m_labelTable.ignoreValue())
            {
                QFont italic = item->font(kLabelNameColumn);
                italic.setItalic(true);
                item->setFont(kLabelNameColumn, italic);
                item->setToolTip(kLabelNameColumn, "Ignore: drawn hatched; nnU-Net neither trains on nor scores these voxels");
            }
            item->setTextAlignment(kLabelVoxelsColumn, Qt::AlignRight | Qt::AlignVCenter);
            m_labelRows[label] = item;
        }
        m_labelTree->resizeColumnToContents(kLabelShowColumn);
        m_labelTree->resizeColumnToContents(kLabelLockColumn);
        m_labelTree->resizeColumnToContents(kLabelValueColumn);
    }
    const QColor absent = palette().color(QPalette::Disabled, QPalette::Text);
    const QColor here = palette().color(QPalette::Active, QPalette::Text);
    for (auto &[label, item] : m_labelRows)
    {
        auto count = m_labelCounts.find(label);
        const long long voxels = (count == m_labelCounts.end()) ? 0 : count->second;
        item->setText(kLabelVoxelsColumn, voxels > 0 ? QLocale().toString(voxels) : QString());
        item->setCheckState(kLabelShowColumn, m_maskLabelVisibility[label] ? Qt::Checked : Qt::Unchecked);
        item->setCheckState(kLabelLockColumn, labelLocked(label) ? Qt::Checked : Qt::Unchecked);
        for (int column = kLabelValueColumn; column < kLabelColumnCount; ++column)
            item->setForeground(column, voxels > 0 ? here : absent);
    }
    if (auto active = m_labelRows.find(activeLabel()); active != m_labelRows.end())
        m_labelTree->setCurrentItem(active->second);
    else
        m_labelTree->setCurrentItem(nullptr);
    if (m_labelFilterEdit)
        filterLabelRows(m_labelFilterEdit->text());
}

void ManualSeedSelector::filterLabelRows(const QString &query)
{
    for (auto &[label, item] : m_labelRows)
        item->setHidden(!LabelTable::matches(label, m_labelTable.nameFor(label), query));
}

void ManualSeedSelector::pickFilteredLabel()
{
    const QString query = m_labelFilterEdit ? m_labelFilterEdit->text().trimmed() : QString();
    if (query.isEmpty())
        return;
    int byValue = -1;
    for (const auto &[label, item] : m_labelRows)
    {
        if (item->isHidden())
            continue;
        const QString name = m_labelTable.nameFor(label);
        if (!name.isEmpty() && name.contains(query, Qt::CaseInsensitive))
        {
            setActiveLabel(label);
            return;
        }
        if (byValue < 0 && QString::number(label) == query)
            byValue = label;
    }
    if (byValue >= 0)
        setActiveLabel(byValue);
}

int ManualSeedSelector::activeLabel() const
{
    return m_labelSelector ? m_labelSelector->value() : 0;
}

void ManualSeedSelector::setActiveLabel(int value)
{
    if (!m_labelSelector)
        return;
    if (value < m_labelSelector->minimum() || value > m_labelSelector->maximum())
    {
        if (m_statusLabel)
            m_statusLabel->setText(QString("Label %1 is outside what the brush can paint (%2 to %3).")
                                       .arg(value)
                                       .arg(m_labelSelector->minimum())
                                       .arg(m_labelSelector->maximum()));
        return;
    }
    m_labelSelector->setValue(value);
    if (m_statusLabel)
        m_statusLabel->setText(QString("Painting with %1.").arg(labelDisplayName(value)));
}

void ManualSeedSelector::updateActiveLabelName()
{
    const int label = activeLabel();
    if (m_activeLabelName)
    {
        const QString name = m_labelTable.nameFor(label);
        m_activeLabelName->setText(name);
        m_activeLabelName->setToolTip(name);
    }
    if (m_labelTree)
    {
        QSignalBlocker blocker(m_labelTree);
        auto row = m_labelRows.find(label);
        m_labelTree->setCurrentItem(row == m_labelRows.end() ? nullptr : row->second);
        if (row != m_labelRows.end())
            m_labelTree->scrollToItem(row->second);
    }
}

bool ManualSeedSelector::loadLabelTable(const QString &path, QString *error)
{
    LabelTable table;
    if (!table.load(path, error))
        return false;
    m_labelTable = std::move(table);
    QSettings().setValue("labels/tablePath", QFileInfo(path).absoluteFilePath());
    m_labelRows.clear(); // names change in place, so the rows are rebuilt
    if (m_labelTree)
        m_labelTree->clear();
    refreshLabelPanel();
    updateActiveLabelName();
    if (m_statusLabel)
        m_statusLabel->setText(QString("Label names from %1: %2 label(s).")
                                   .arg(QFileInfo(path).fileName())
                                   .arg(m_labelTable.entries().size()));
    return true;
}

int ManualSeedSelector::editedLabelAt(int x, int y, int z) const
{
    if (activeMaskPending() || m_maskData.empty() || x < 0 || y < 0 || z < 0 ||
        m_maskDimX != m_image.getSizeX() || m_maskDimY != m_image.getSizeY() ||
        x >= static_cast<int>(m_maskDimX) || y >= static_cast<int>(m_maskDimY) ||
        z >= static_cast<int>(m_image.getSizeZ()))
        return -1;
    const unsigned mappedZ = mapDepthIndex(static_cast<unsigned>(z), m_image.getSizeZ(), m_maskDimZ);
    const size_t index = size_t(x) + size_t(y) * m_maskDimX + size_t(mappedZ) * m_maskDimX * m_maskDimY;
    return index < m_maskData.size() ? m_maskData[index] : -1;
}

void ManualSeedSelector::setLabelLocked(int label, bool locked)
{
    if (label <= 0 || locked == labelLocked(label))
        return;
    if (locked)
        m_lockedLabels.insert(label);
    else
        m_lockedLabels.erase(label);
    refreshLabelPanel();
    if (m_statusLabel)
        m_statusLabel->setText(QString("%1 %2.").arg(labelDisplayName(label), locked ? "locked" : "unlocked"));
}

void ManualSeedSelector::setPaintOver(PaintOver target, int label)
{
    m_paintOver = target;
    m_paintOverLabel = label;
    if (m_paintOverCombo)
    {
        QSignalBlocker blocker(m_paintOverCombo);
        m_paintOverCombo->setCurrentIndex(m_paintOverCombo->findData(int(target)));
    }
    if (m_paintOverLabelSpin)
    {
        QSignalBlocker blocker(m_paintOverLabelSpin);
        m_paintOverLabelSpin->setValue(label);
        m_paintOverLabelSpin->setEnabled(target == PaintOver::OneLabel);
    }
}

bool ManualSeedSelector::maskWriteAllowed(int before, int after, bool brush) const
{
    if (before == after)
        return true;
    if (labelLocked(before) || labelLocked(after))
        return false;
    if (!brush)
        return true;
    switch (m_paintOver)
    {
    case PaintOver::Background:
        return before == 0;
    case PaintOver::OneLabel:
        return before == m_paintOverLabel;
    case PaintOver::AnyUnlocked:
        break;
    }
    return true;
}

void ManualSeedSelector::reportLockedLabel(int label)
{
    if (m_statusLabel)
        m_statusLabel->setText(QString("%1 is locked: unlock it in Labels to paint or erase it.").arg(labelDisplayName(label)));
}

bool ManualSeedSelector::editedMaskReady()
{
    commitMaskEdit();
    if (activeMaskPending())
        ensureActiveMaskLoaded();
    return !m_maskData.empty() && m_maskDimX > 0 && m_maskDimY > 0 && m_maskDimZ > 0 &&
           m_maskData.size() == size_t(m_maskDimX) * m_maskDimY * m_maskDimZ;
}

double ManualSeedSelector::voxelVolumeMm3() const
{
    const std::array<double, 3> spacing = brushSpacing();
    return spacing[0] * spacing[1] * spacing[2];
}

std::vector<label_ops::Piece> ManualSeedSelector::labelPieces(int label)
{
    if (!editedMaskReady())
        return {};
    return label_ops::pieces(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, label);
}

long long ManualSeedSelector::finishLabelOperation(const char *name, long long changed, long long refused)
{
    if (m_maskHistory.commit())
        applyMaskLabelDelta(m_maskHistory.lastLabelDelta());
    m_mask3DDirty = true;
    updateMaskUndoControls();
    updateViews();
    if (m_statusLabel)
    {
        QString text = QString("%1: %2 voxel(s) changed").arg(name).arg(QLocale().toString(changed));
        if (refused > 0)
            text += QString(", %1 kept by locks").arg(QLocale().toString(refused));
        m_statusLabel->setText(text + ".");
    }
    return changed;
}

long long ManualSeedSelector::writeLabelOperation(const char *name, const std::vector<std::size_t> &indices,
                                                  int newValue, bool brushRule)
{
    m_maskHistory.begin(name);
    long long changed = 0;
    long long refused = 0;
    for (const std::size_t index : indices)
    {
        if (m_maskData[index] == newValue)
            continue;
        if (maskWriteAllowed(m_maskData[index], newValue, brushRule))
        {
            m_maskHistory.write(m_maskData, index, newValue);
            ++changed;
        }
        else
            ++refused;
    }
    return finishLabelOperation(name, changed, refused);
}

long long ManualSeedSelector::remapLabelOperation(const char *name, const std::map<int, int> &remap)
{
    m_maskHistory.begin(name);
    long long changed = 0;
    long long refused = 0;
    for (std::size_t i = 0; i < m_maskData.size(); ++i)
    {
        const auto it = remap.find(m_maskData[i]);
        if (it == remap.end())
            continue;
        if (it->second == m_maskData[i])
            continue;
        if (maskWriteAllowed(m_maskData[i], it->second, false))
        {
            m_maskHistory.write(m_maskData, i, it->second);
            ++changed;
        }
        else
            ++refused;
    }
    return finishLabelOperation(name, changed, refused);
}

long long ManualSeedSelector::removeLabelIslands(int label, double maxMm3)
{
    if (label <= 0 || !editedMaskReady())
        return 0;
    const std::array<unsigned, 3> dims{m_maskDimX, m_maskDimY, m_maskDimZ};
    const double voxelMm3 = voxelVolumeMm3();
    std::vector<std::size_t> islands;
    for (const label_ops::Piece &piece : label_ops::pieces(m_maskData, dims, label))
    {
        if (piece.voxels * voxelMm3 > maxMm3)
            continue;
        const std::vector<std::size_t> voxels = label_ops::pieceAt(m_maskData, dims, piece.seed);
        islands.insert(islands.end(), voxels.begin(), voxels.end());
    }
    return writeLabelOperation("Remove islands", islands, 0);
}

long long ManualSeedSelector::keepLargestPiece(int label)
{
    if (label <= 0 || !editedMaskReady())
        return 0;
    const std::array<unsigned, 3> dims{m_maskDimX, m_maskDimY, m_maskDimZ};
    const std::vector<label_ops::Piece> found = label_ops::pieces(m_maskData, dims, label);
    std::vector<std::size_t> rest;
    for (std::size_t i = 1; i < found.size(); ++i)
    {
        const std::vector<std::size_t> voxels = label_ops::pieceAt(m_maskData, dims, found[i].seed);
        rest.insert(rest.end(), voxels.begin(), voxels.end());
    }
    return writeLabelOperation("Keep largest piece", rest, 0);
}

long long ManualSeedSelector::relabelPieceAt(int x, int y, int z, int newLabel)
{
    if (newLabel < 0 || !editedMaskReady())
        return 0;
    const int here = editedLabelAt(x, y, z);
    if (here <= 0 || here == newLabel)
        return 0;
    const unsigned mappedZ = mapDepthIndex(static_cast<unsigned>(z), m_image.getSizeZ(), m_maskDimZ);
    const size_t seed = size_t(x) + size_t(y) * m_maskDimX + size_t(mappedZ) * m_maskDimX * m_maskDimY;
    return writeLabelOperation("Relabel piece",
                               label_ops::pieceAt(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, seed), newLabel);
}

long long ManualSeedSelector::fillLabelHoles(int label, int planeAxis)
{
    if (label <= 0 || !editedMaskReady())
        return 0;
    if (labelLocked(label))
    {
        reportLockedLabel(label);
        return 0;
    }
    return writeLabelOperation(planeAxis < 0 ? "Fill holes" : "Fill holes on slices",
                               label_ops::holes(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, label, planeAxis),
                               label, true);
}

long long ManualSeedSelector::growLabel(int label)
{
    if (label <= 0 || !editedMaskReady())
        return 0;
    if (labelLocked(label))
    {
        reportLockedLabel(label);
        return 0;
    }
    return writeLabelOperation("Grow by one voxel",
                               label_ops::dilation(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, label), label, true);
}

long long ManualSeedSelector::shrinkLabel(int label)
{
    if (label <= 0 || !editedMaskReady())
        return 0;
    return writeLabelOperation("Shrink by one voxel",
                               label_ops::erosion(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, label), 0);
}

long long ManualSeedSelector::smoothLabel(int label)
{
    if (label <= 0 || !editedMaskReady())
        return 0;
    if (labelLocked(label))
    {
        reportLockedLabel(label);
        return 0;
    }
    const label_ops::Smoothing smooth = label_ops::majority(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, label);
    const char *name = "Smooth";
    m_maskHistory.begin(name);
    long long changed = 0;
    long long refused = 0;
    for (const std::size_t index : smooth.add)
    {
        if (maskWriteAllowed(m_maskData[index], label, true))
        {
            m_maskHistory.write(m_maskData, index, label);
            ++changed;
        }
        else
            ++refused;
    }
    for (const std::size_t index : smooth.remove)
    {
        m_maskHistory.write(m_maskData, index, 0);
        ++changed;
    }
    return finishLabelOperation(name, changed, refused);
}

long long ManualSeedSelector::swapLabels(int a, int b)
{
    if (a <= 0 || b <= 0 || a == b || !editedMaskReady())
        return 0;
    return remapLabelOperation("Swap labels", {{a, b}, {b, a}});
}

void ManualSeedSelector::setMaskOutlineOnly(bool outline)
{
    m_maskOutlineOnly = outline;
    if (m_maskOutlineCheck && m_maskOutlineCheck->isChecked() != outline)
    {
        QSignalBlocker blocker(m_maskOutlineCheck);
        m_maskOutlineCheck->setChecked(outline);
    }
    updateViews();
}

void ManualSeedSelector::setFillTolerance(double tolerance)
{
    m_fillTolerance = std::max(0.0, tolerance);
    if (m_fillToleranceSpin && m_fillToleranceSpin->value() != m_fillTolerance)
    {
        QSignalBlocker blocker(m_fillToleranceSpin);
        m_fillToleranceSpin->setValue(m_fillTolerance);
    }
}

bool ManualSeedSelector::fillRegionAt(int x, int y, int z, int planeAxis, std::vector<std::size_t> &region)
{
    region.clear();
    const unsigned sx = m_image.getSizeX();
    const unsigned sy = m_image.getSizeY();
    const unsigned sz = m_image.getSizeZ();
    if (sx == 0 || !m_image.buffer() || x < 0 || y < 0 || z < 0 || unsigned(x) >= sx || unsigned(y) >= sy ||
        unsigned(z) >= sz)
        return false;
    if (activeMaskPending())
        ensureActiveMaskLoaded();
    if (m_maskData.empty())
    {
        m_maskData.assign(size_t(sx) * sy * sz, 0);
        m_maskDimX = sx;
        m_maskDimY = sy;
        m_maskDimZ = sz;
    }
    if (m_maskDimX != sx || m_maskDimY != sy || m_maskDimZ != sz)
    {
        if (m_statusLabel)
            m_statusLabel->setText("Fill needs a mask on the image's grid.");
        return false;
    }
    const int label = activeLabel();
    if (labelLocked(label))
    {
        reportLockedLabel(label);
        return false;
    }
    const size_t seed = size_t(x) + size_t(y) * sx + size_t(z) * sx * sy;
    const double value = m_image.buffer()[seed];
    const flood_fill::Outcome outcome =
        flood_fill::region(m_maskData, m_image.buffer(), {sx, sy, sz}, seed, value - m_fillTolerance,
                           value + m_fillTolerance, planeAxis, kFloodFillMaxVoxels, region);
    if (outcome == flood_fill::Outcome::TooLarge)
    {
        if (m_statusLabel)
            m_statusLabel->setText(QString("Fill stopped: the region passed %1 voxels. Lower the tolerance, or fill on one slice.")
                                       .arg(QLocale().toString(qulonglong(kFloodFillMaxVoxels))));
        return false;
    }
    return outcome == flood_fill::Outcome::Filled;
}

long long ManualSeedSelector::floodFillAt(int x, int y, int z, int planeAxis)
{
    commitMaskEdit();
    std::vector<size_t> region;
    if (!fillRegionAt(x, y, z, planeAxis, region))
        return 0;
    return writeLabelOperation("Fill", region, activeLabel(), true);
}

void ManualSeedSelector::fillStrokeAt(const std::array<int, 3> &voxel, int planeAxis)
{
    if (m_fillStrokeStopped || voxel[0] < 0 || voxel[1] < 0 || voxel[2] < 0 ||
        unsigned(voxel[0]) >= m_image.getSizeX() || unsigned(voxel[1]) >= m_image.getSizeY() ||
        unsigned(voxel[2]) >= m_image.getSizeZ())
        return;
    const int label = activeLabel();
    const size_t sx = m_maskDimX;
    const size_t sy = m_maskDimY;
    const size_t index = size_t(voxel[0]) + size_t(voxel[1]) * sx + size_t(voxel[2]) * sx * sy;
    // Dragging over what the stroke has filled already costs no flood.
    if (m_maskDimX == m_image.getSizeX() && m_maskDimY == m_image.getSizeY() && m_maskDimZ == m_image.getSizeZ() &&
        index < m_maskData.size() && m_maskData[index] == label)
        return;
    std::vector<size_t> region;
    if (!fillRegionAt(voxel[0], voxel[1], voxel[2], planeAxis, region))
    {
        // A lock or the size limit holds for the whole stroke; past the limit every voxel the
        // drag crosses in that region would flood it again.
        m_fillStrokeStopped = true;
        return;
    }
    if (region.empty())
        return;
    m_maskHistory.begin("Fill");
    for (const size_t i : region)
    {
        if (m_maskData[i] == label)
            continue;
        if (maskWriteAllowed(m_maskData[i], label, true))
        {
            m_maskHistory.write(m_maskData, i, label);
            ++m_fillStrokeChanged;
        }
        else
            ++m_fillStrokeRefused;
    }
    m_mask3DDirty = true;
    noteActiveMaskLabel(label);
    if (m_statusLabel)
    {
        QString text = QString("Fill: %1 voxel(s) changed").arg(QLocale().toString(m_fillStrokeChanged));
        if (m_fillStrokeRefused > 0)
            text += QString(", %1 kept by locks").arg(QLocale().toString(m_fillStrokeRefused));
        m_statusLabel->setText(text + ".");
    }
}

QString ManualSeedSelector::rectangleEraseRefusal()
{
    if (!m_enable3DView)
        return "turn on Show 3D; nothing is erased that the 3D view does not draw.";
    if (!editedMaskReady())
        return "no mask is being edited.";
    if (hasImage() && (m_maskDimX != m_image.getSizeX() || m_maskDimY != m_image.getSizeY() ||
                       m_maskDimZ != m_image.getSizeZ()))
        return "the edited mask is not on the image's grid.";
    const MaskLayer *style = activeMaskStyle();
    if (style && !style->visible)
        return "the edited mask is hidden; open its eye in Masks first.";
    return {};
}

std::vector<std::size_t> ManualSeedSelector::maskVoxelsInRectangle(const ScreenRectangle &rectangle,
                                                                   const std::function<bool(int)> &erasable) const
{
    std::vector<std::size_t> inside;
    int runLabel = 0; // labels come in runs: one erasable() call per run, not per voxel
    bool runErasable = false;
    std::size_t i = 0;
    for (unsigned z = 0; z < m_maskDimZ; ++z)
        for (unsigned y = 0; y < m_maskDimY; ++y)
            for (unsigned x = 0; x < m_maskDimX; ++x, ++i)
            {
                const int value = m_maskData[i];
                if (value == 0)
                    continue;
                if (value != runLabel)
                {
                    runLabel = value;
                    runErasable = erasable(value);
                }
                if (runErasable && rectangle.containsVoxel(int(x), int(y), int(z)))
                    inside.push_back(i);
            }
    return inside;
}

long long ManualSeedSelector::eraseActiveLabelIn(const ScreenRectangle &rectangle)
{
    const auto refuse = [this](const QString &why)
    {
        if (m_statusLabel)
            m_statusLabel->setText("3D erase: " + why);
        return 0LL;
    };
    const int label = activeLabel();
    if (label <= 0)
        return refuse("choose the label to erase first.");
    const QString why = rectangleEraseRefusal();
    if (!why.isEmpty())
        return refuse(why);
    if (!maskLabelVisible(label))
        return refuse(QString("%1 is hidden; tick its Show box first.").arg(labelDisplayName(label)));
    if (labelLocked(label))
    {
        reportLockedLabel(label);
        return 0;
    }
    const std::vector<std::size_t> inside =
        maskVoxelsInRectangle(rectangle, [label](int value) { return value == label; });
    if (inside.empty())
        return refuse(QString("no voxel of %1 inside the rectangle.").arg(labelDisplayName(label)));
    return writeLabelOperation("3D erase", inside, 0);
}

long long ManualSeedSelector::eraseShownLabelsIn(const ScreenRectangle &rectangle)
{
    const auto refuse = [this](const QString &why)
    {
        if (m_statusLabel)
            m_statusLabel->setText("3D erase: " + why);
        return 0LL;
    };
    const QString why = rectangleEraseRefusal();
    if (!why.isEmpty())
        return refuse(why);
    // Negative values are background to the surface, so not drawn. Locked labels are collected
    // too, so the status line counts them as kept by locks.
    const std::vector<std::size_t> inside =
        maskVoxelsInRectangle(rectangle, [this](int value) { return value > 0 && maskLabelVisible(value); });
    if (inside.empty())
        return refuse("no voxel of a shown label inside the rectangle.");
    return writeLabelOperation("3D erase", inside, 0);
}

long long ManualSeedSelector::fillBetweenSlices(int label, int normalAxis)
{
    if (label <= 0 || normalAxis < 0 || normalAxis > 2 || !editedMaskReady())
        return 0;
    if (m_maskDimZ != m_image.getSizeZ())
    {
        if (m_statusLabel)
            m_statusLabel->setText("Fill between slices needs a mask with the image's depth.");
        return 0;
    }
    if (labelLocked(label))
    {
        reportLockedLabel(label);
        return 0;
    }
    const slice_fill::Result fill =
        slice_fill::fillBetweenSlices(m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}, brushSpacing(), label, normalAxis);
    const long long changed = writeLabelOperation("Fill between slices", fill.voxels, label, true);
    if (m_statusLabel)
    {
        if (fill.gaps.empty())
            m_statusLabel->setText(QString("Fill between slices: %1 has no empty slices between two drawn ones on that axis.")
                                       .arg(labelDisplayName(label)));
        else
            m_statusLabel->setText(QString("Fill between slices: %1 voxel(s) of %2 in %3 slice(s) across %4 gap(s).")
                                       .arg(QLocale().toString(changed))
                                       .arg(labelDisplayName(label))
                                       .arg(fill.filledSlices)
                                       .arg(fill.gaps.size()));
    }
    return changed;
}

long long ManualSeedSelector::mergeLabelInto(int from, int to)
{
    if (from <= 0 || to < 0 || from == to || !editedMaskReady())
        return 0;
    return remapLabelOperation("Merge labels", {{from, to}});
}

void ManualSeedSelector::showLabelPieces(int label)
{
    const std::vector<label_ops::Piece> found = labelPieces(label);
    const double voxelMm3 = voxelVolumeMm3();
    QStringList lines;
    const size_t shown = std::min<size_t>(found.size(), 12);
    for (size_t i = 0; i < shown; ++i)
    {
        const size_t seed = found[i].seed;
        const size_t plane = size_t(m_maskDimX) * m_maskDimY;
        lines << QString("%1. %2 mm³ (%3 voxels), from x %4 y %5 z %6")
                     .arg(i + 1)
                     .arg(found[i].voxels * voxelMm3, 0, 'f', 1)
                     .arg(QLocale().toString(found[i].voxels))
                     .arg(seed % m_maskDimX)
                     .arg((seed / m_maskDimX) % m_maskDimY)
                     .arg(seed / plane);
    }
    if (found.size() > shown)
        lines << QString("... and %1 more").arg(found.size() - shown);
    QMessageBox::information(this, "Pieces",
                             found.empty() ? QString("%1 is not in the edited mask.").arg(labelDisplayName(label))
                                           : QString("%1 is in %2 piece(s):\n\n%3")
                                                 .arg(labelDisplayName(label))
                                                 .arg(found.size())
                                                 .arg(lines.join('\n')));
}

bool ManualSeedSelector::pickActiveLabelAt(int x, int y, int z)
{
    const int label = editedLabelAt(x, y, z);
    if (label <= 0)
    {
        if (m_statusLabel)
            m_statusLabel->setText("No label of the edited mask here.");
        return false;
    }
    setActiveLabel(label);
    return activeLabel() == label;
}

void ManualSeedSelector::filterActiveMaskByThreshold()
{
    if (!hasImage())
    {
        QMessageBox::information(this, "Mask Threshold", "Load an image before filtering a mask by threshold.");
        return;
    }

    QString selectedMaskPath;
    if (m_maskList && m_maskList->currentItem())
        selectedMaskPath = QDir::cleanPath(QFileInfo(m_maskList->currentItem()->data(kPathRole).toString()).absoluteFilePath());

    QString activeMaskPath = QDir::cleanPath(QFileInfo(QString::fromStdString(m_loadedMaskPath)).absoluteFilePath());
    if (!selectedMaskPath.isEmpty() && selectedMaskPath != activeMaskPath)
    {
        if (!selectActiveMask(selectedMaskPath))
            return;
        activeMaskPath = selectedMaskPath;
    }
    // Thresholding a mask is pointless without seeing what it did to it, and
    // the threshold itself needs the voxels either way.
    if (!setActiveMaskVisible())
        return;
    updateViews();

    if (m_maskData.empty() || m_maskDimX == 0 || m_maskDimY == 0 || m_maskDimZ == 0)
    {
        QMessageBox::information(this, "Mask Threshold", "Load a mask before applying threshold filtering.");
        return;
    }

    if (m_maskDimX != m_image.getSizeX() || m_maskDimY != m_image.getSizeY())
    {
        QMessageBox::warning(this, "Mask Threshold", "Threshold filtering requires matching X/Y dimensions between image and mask.");
        return;
    }

    bool ok = false;
    const double threshold = QInputDialog::getDouble(
        this,
        "Mask Threshold",
        "Remove mask voxels where image intensity is >= threshold (HU):",
        -200.0,
        -4096.0,
        4096.0,
        1,
        &ok);
    if (!ok)
        return;

    QApplication::setOverrideCursor(Qt::WaitCursor);

    const unsigned int imageSX = m_image.getSizeX();
    const unsigned int imageSY = m_image.getSizeY();
    const unsigned int imageSZ = m_image.getSizeZ();
    const size_t maskPlaneStride = size_t(m_maskDimX) * size_t(m_maskDimY);

    size_t removedCount = 0;
    m_maskHistory.begin("Threshold");
    for (unsigned int z = 0; z < imageSZ; ++z)
    {
        const unsigned int mappedZ = mapDepthIndex(z, imageSZ, m_maskDimZ);
        const size_t maskZOffset = size_t(mappedZ) * maskPlaneStride;
        for (unsigned int y = 0; y < imageSY; ++y)
        {
            const size_t rowOffset = size_t(y) * m_maskDimX;
            for (unsigned int x = 0; x < imageSX; ++x)
            {
                const size_t maskIdx = size_t(x) + rowOffset + maskZOffset;
                if (m_maskData[maskIdx] == 0)
                    continue;
                if (m_image.getVoxelValue(x, y, z) >= static_cast<float>(threshold) &&
                    maskWriteAllowed(m_maskData[maskIdx], 0, false))
                {
                    m_maskHistory.write(m_maskData, maskIdx, 0);
                    ++removedCount;
                }
            }
        }
    }
    if (m_maskHistory.commit())
        applyMaskLabelDelta(m_maskHistory.lastLabelDelta()); // a label may have been fully removed
    updateMaskUndoControls();

    QApplication::restoreOverrideCursor();

    m_mask3DDirty = true;
    updateViews();

    const QString maskName = !activeMaskPath.isEmpty()
                                 ? QFileInfo(activeMaskPath).fileName()
                                 : QString("current mask");
    if (m_statusLabel)
    {
        m_statusLabel->setText(
            QString("Mask threshold applied to %1: removed %2 voxel(s) with image intensity >= %3 HU.")
                .arg(maskName)
                .arg(removedCount)
                .arg(threshold, 0, 'f', 1));
    }
}

namespace
{
bool isPngPath(const std::string &path)
{
    return QString::fromStdString(path).endsWith(".png", Qt::CaseInsensitive);
}
} // namespace

// The edited mask as a PNG: 8-bit up to label 255, 16-bit up to 65535, refused beyond.
bool ManualSeedSelector::savePngLabels(const std::string &path, QString *error)
{
    const auto fail = [error](const QString &message)
    {
        if (error)
            *error = message;
        return false;
    };
    if (m_image.getSizeX() == 0 || m_image.getSizeY() == 0 || m_image.getSizeZ() == 0)
        return fail("No image loaded.");
    if (m_maskData.empty() && isPlanarImage())
    {
        m_maskDimX = m_image.getSizeX();
        m_maskDimY = m_image.getSizeY();
        m_maskDimZ = 1;
        m_maskData.assign(size_t(m_maskDimX) * m_maskDimY, 0);
    }
    if (m_maskDimZ != 1)
        return fail("A PNG label image holds one slice; this mask has " + QString::number(m_maskDimZ) +
                    " slices. Save a one-slice mask as PNG, or save as NIfTI.");
    if (m_maskData.size() != size_t(m_maskDimX) * m_maskDimY)
        return fail("The mask size does not match its dimensions.");
    int largest = 0;
    for (const int v : m_maskData)
    {
        if (v < 0)
            return fail("A PNG label image cannot hold negative labels.");
        largest = std::max(largest, v);
    }
    if (largest > std::numeric_limits<uint16_t>::max())
        return fail(QString("Label %1 exceeds the 65535 limit of a PNG label image.").arg(largest));

    const auto write = [&](auto pixelTag)
    {
        using PixelType = decltype(pixelTag);
        using ImageType = itk::Image<PixelType, 2>;
        typename ImageType::Pointer out = ImageType::New();
        typename ImageType::SizeType size;
        size[0] = m_maskDimX;
        size[1] = m_maskDimY;
        typename ImageType::RegionType region;
        region.SetSize(size);
        out->SetRegions(region);
        out->Allocate();
        PixelType *buffer = out->GetBufferPointer();
        for (size_t i = 0; i < m_maskData.size(); ++i)
            buffer[i] = static_cast<PixelType>(m_maskData[i]);
        auto writer = itk::ImageFileWriter<ImageType>::New();
        writer->SetFileName(path);
        writer->SetInput(out);
        writer->Update();
    };
    try
    {
        if (largest <= std::numeric_limits<uint8_t>::max())
            write(uint8_t{});
        else
            write(uint16_t{});
    }
    catch (const std::exception &e)
    {
        return fail(QString("Failed: %1").arg(e.what()));
    }
    return true;
}

bool ManualSeedSelector::saveActiveMaskTo(const std::string &path, QString *error)
{
    // Writing before the deferred read would save a blank volume over a mask
    // the user only meant to select.
    if (activeMaskPending())
        ensureActiveMaskLoaded();

    const auto fail = [error](const QString &message)
    {
        if (error)
            *error = message;
        return false;
    };

    try
    {
        if (isPngPath(path))
        {
            const bool saved = savePngLabels(path, error);
            if (saved)
                noteMaskSaved();
            return saved;
        }

        using PixelType = int16_t;
        using ImageType = itk::Image<PixelType, 3>;
        using WriterType = itk::ImageFileWriter<ImageType>;

        ImageType::Pointer out = ImageType::New();
        ImageType::RegionType region;
        ImageType::IndexType start;
        start.Fill(0);
        ImageType::SizeType size;
        unsigned int sx = m_image.getSizeX();
        unsigned int sy = m_image.getSizeY();
        unsigned int sz = m_image.getSizeZ();
        if (sx == 0 || sy == 0 || sz == 0)
        {
            return fail("No image loaded.");
        }
        size[0] = static_cast<ImageType::SizeValueType>(sx);
        size[1] = static_cast<ImageType::SizeValueType>(sy);
        size[2] = static_cast<ImageType::SizeValueType>(sz);
        region.SetIndex(start);
        region.SetSize(size);
        out->SetRegions(region);
        // On the image's grid: without this the mask is written at the origin with 1 mm
        // voxels and no orientation, and no longer lines up with its image anywhere else.
        m_image.copyGeometryTo(out.GetPointer());
        out->Allocate();

        if (m_maskData.empty())
        {
            m_maskData.assign(size_t(sx) * size_t(sy) * size_t(sz), 0);
            m_maskDimX = sx;
            m_maskDimY = sy;
            m_maskDimZ = sz;
        }

        const bool maskDimsKnown = (m_maskDimX > 0 && m_maskDimY > 0 && m_maskDimZ > 0);
        const size_t expectedMaskTotal = maskDimsKnown ? (size_t(m_maskDimX) * size_t(m_maskDimY) * size_t(m_maskDimZ)) : 0;
        const bool canSampleMask = (!m_maskData.empty() &&
                                    maskDimsKnown &&
                                    m_maskData.size() == expectedMaskTotal &&
                                    m_maskDimX == sx &&
                                    m_maskDimY == sy);

        itk::ImageRegionIterator<ImageType> it(out, region);
        size_t idx = 0;
        const size_t imagePlaneStride = size_t(sx) * size_t(sy);
        const size_t maskPlaneStride = size_t(m_maskDimX) * size_t(m_maskDimY);
        for (it.GoToBegin(); !it.IsAtEnd(); ++it, ++idx)
        {
            int v = 0;
            if (canSampleMask)
            {
                const unsigned int x = static_cast<unsigned int>(idx % sx);
                const unsigned int y = static_cast<unsigned int>((idx / sx) % sy);
                const unsigned int z = static_cast<unsigned int>(idx / imagePlaneStride);
                const unsigned int mappedZ = mapDepthIndex(z, sz, m_maskDimZ);
                const size_t maskIdx = size_t(x) + size_t(y) * m_maskDimX + size_t(mappedZ) * maskPlaneStride;
                v = m_maskData[maskIdx];
            }
            if (v < std::numeric_limits<PixelType>::min())
                v = std::numeric_limits<PixelType>::min();
            if (v > std::numeric_limits<PixelType>::max())
                v = std::numeric_limits<PixelType>::max();
            it.Set(static_cast<PixelType>(v));
        }

        std::string outpath = path;
        auto has_suffix = [](const std::string &p, const std::string &suf)
        {
            if (p.size() < suf.size())
                return false;
            return p.compare(p.size() - suf.size(), suf.size(), suf) == 0;
        };
        if (!has_suffix(outpath, ".nii") && !has_suffix(outpath, ".nii.gz"))
        {
            outpath += ".nii.gz";
        }

        WriterType::Pointer writer = WriterType::New();
        itk::NiftiImageIO::Pointer nio = itk::NiftiImageIO::New();
        writer->SetImageIO(nio);
        writer->SetFileName(outpath);
        writer->SetInput(out);
        writer->Update();
        noteMaskSaved();
        return true;
    }
    catch (const std::exception &e)
    {
        return fail(QString("Failed: %1").arg(e.what()));
    }
}

bool ManualSeedSelector::saveMaskToFile()
{
    const QString niftiFilter = "NIfTI files (*.nii *.nii.gz)";
    const QString pngFilter = "PNG label image (*.png)";
    const QString filters = isPlanarImage() ? niftiFilter + ";;" + pngFilter : niftiFilter;
    // Opens on the mask being edited, so saving it back is one confirmation away.
    const QString open = activeMaskPending() ? QString::fromStdString(m_pendingActiveMaskPath) : activeMaskPath();
    const QString start = UiUtils::maskSaveStartPath(open, isPlanarImage());
    QString selected = (isPlanarImage() && start.endsWith(".png", Qt::CaseInsensitive)) ? pngFilter : niftiFilter;
    QString f = QFileDialog::getSaveFileName(this, "Save Mask", start, filters, &selected);
    if (f.isEmpty())
        return false;
    if (selected == pngFilter && QFileInfo(f).suffix().isEmpty())
        f += ".png";
    QString error;
    if (!saveActiveMaskTo(f.toStdString(), &error))
    {
        QMessageBox::critical(this, "Save Mask", error);
        return false;
    }
    return true;
}

bool ManualSeedSelector::loadMaskFromFile(const std::string &path)
{
    const QString absoluteMaskPath = QDir::cleanPath(QFileInfo(QString::fromStdString(path)).absoluteFilePath());
    const bool hasImage = (m_image.getSizeX() > 0 && m_image.getSizeY() > 0 && m_image.getSizeZ() > 0);

    // The read replaces the edited buffer and, for a drawn mask, that mask's voxels.
    MaskEditLoss loss;
    loss.releasesEdited = true;
    loss.path = absoluteMaskPath;
    if (!confirmMaskEditLoss(QString("Loading %1").arg(QFileInfo(absoluteMaskPath).fileName()), loss))
        return false;

    // Read first, take the buffer over second: a failed read must not cost the
    // mask that is already loaded.
    MaskVolume volume;
    QString error;
    if (!readMaskVolume(path, numpyOptionsForMask(), volume, &error))
    {
        QMessageBox::critical(this, "Load Mask", error.isEmpty() ? QString("Failed to read %1").arg(absoluteMaskPath) : error);
        return false;
    }

    if (hasImage && (volume.dimX != m_image.getSizeX() || volume.dimY != m_image.getSizeY()))
    {
        const QString msg = QString("Mask dimensions (%1 x %2 x %3) do not match image dimensions (%4 x %5 x %6). "
                                    "Overlay requires matching X/Y dimensions.")
                                .arg(volume.dimX)
                                .arg(volume.dimY)
                                .arg(volume.dimZ)
                                .arg(m_image.getSizeX())
                                .arg(m_image.getSizeY())
                                .arg(m_image.getSizeZ());
        QMessageBox::warning(this, "Load Mask", msg);
        if (m_statusLabel)
            m_statusLabel->setText("Mask not overlaid: X/Y dimensions do not match current image.");

        // The buffer is emptied, so the mask that was in it keeps being drawn
        // only if its eye is open — the same rule as loading a mask that fits.
        releaseActiveMaskLayer();
        m_loadedMaskPath.clear();
        m_pendingActiveMaskPath.clear();
        m_maskData.clear();
        m_maskHistory.reset(true);
        m_maskDimX = 0;
        m_maskDimY = 0;
        m_maskDimZ = 0;
        m_maskSpacingX = m_image.getSpacingX();
        m_maskSpacingY = m_image.getSpacingY();
        m_maskSpacingZ = m_image.getSpacingZ();
        m_mask3DDirty = true;
        return false;
    }

    releaseActiveMaskLayer();

    if (hasImage)
    {
        m_maskSpacingX = m_image.getSpacingX();
        m_maskSpacingY = m_image.getSpacingY();
        m_maskSpacingZ = m_image.getSpacingZ();
    }
    else
    {
        m_maskSpacingX = volume.spacingX;
        m_maskSpacingY = volume.spacingY;
        m_maskSpacingZ = volume.spacingZ;
    }
    m_maskDimX = volume.dimX;
    m_maskDimY = volume.dimY;
    m_maskDimZ = volume.dimZ;
    m_maskData = std::move(volume.data);
    m_maskHistory.reset(true);
    m_loadedMaskPath = absoluteMaskPath.toStdString();
    m_pendingActiveMaskPath.clear();
    adoptActiveMaskLayer(absoluteMaskPath);

    if (hasImage && m_maskDimZ != m_image.getSizeZ() && m_statusLabel)
    {
        m_statusLabel->setText(QString("Loaded mask with depth mismatch (%1 vs %2): overlay adapted to image height.")
                                   .arg(m_maskDimZ)
                                   .arg(m_image.getSizeZ()));
    }

    if (!hasImage && m_show3DCheck && !m_show3DCheck->isChecked())
    {
        // In mask-only mode, ensure render window actually shows the loaded mask.
        QSignalBlocker blocker(m_show3DCheck);
        m_show3DCheck->setChecked(true);
        m_enable3DView = true;
        if (m_mask3DView)
            m_mask3DView->setMaskVisible(true);
    }

    m_mask3DDirty = true;
    rebuildMaskLabelFilter();
    return true;
}

void ManualSeedSelector::paintAxialMask(int x, int y)
{
    paintMaskAt(SlicePlane::Axial, x, y);
}

void ManualSeedSelector::paintSagittalMask(int x, int y)
{
    paintMaskAt(SlicePlane::Sagittal, x, y);
}

void ManualSeedSelector::paintCoronalMask(int x, int y)
{
    paintMaskAt(SlicePlane::Coronal, x, y);
}

std::array<double, 3> ManualSeedSelector::brushSpacing() const
{
    std::array<double, 3> spacing{m_image.getSpacingX(), m_image.getSpacingY(), m_image.getSpacingZ()};
    for (double &s : spacing)
        if (!(s > 0.0) || !std::isfinite(s))
            s = 1.0;
    return spacing;
}

void ManualSeedSelector::paintMaskAt(SlicePlane plane, int u, int v)
{
    if (m_image.getSizeX() == 0 || !m_labelSelector)
        return;
    std::pair<int, int> axes{0, 1};
    switch (plane)
    {
    case SlicePlane::Axial:
        axes = {0, 1};
        break;
    case SlicePlane::Sagittal:
        axes = {1, 2};
        break;
    case SlicePlane::Coronal:
        axes = {0, 2};
        break;
    }
    const auto centerAt = [&](int pu, int pv) -> std::array<int, 3>
    {
        switch (plane)
        {
        case SlicePlane::Sagittal:
            return {m_sagittalSlider->value(), pu, pv};
        case SlicePlane::Coronal:
            return {pu, m_coronalSlider->value(), pv};
        case SlicePlane::Axial:
        default:
            return {pu, pv, m_axialSlider->value()};
        }
    };
    if (m_maskMode == 3)
    {
        // Every voxel the pointer crosses fills its region, so a drag fills as it goes. The
        // press and its moves are one undo step, committed on release like a brush stroke.
        const int normal = 3 - axes.first - axes.second;
        const int planeAxis = m_brushSphere ? -1 : normal;
        if (!m_lastBrushStamp || m_lastBrushStamp->plane != plane)
        {
            m_fillStrokeChanged = 0;
            m_fillStrokeRefused = 0;
            m_fillStrokeStopped = false;
            m_lastBrushStamp = BrushStamp{plane, u, v};
            fillStrokeAt(centerAt(u, v), planeAxis);
        }
        else
        {
            const BrushStamp from = *m_lastBrushStamp;
            m_lastBrushStamp = BrushStamp{plane, u, v};
            const int du = u - from.u;
            const int dv = v - from.v;
            const int steps = std::max(std::abs(du), std::abs(dv));
            for (int i = 1; i <= steps; ++i)
                fillStrokeAt(centerAt(from.u + static_cast<int>(std::lround(double(i) * du / steps)),
                                      from.v + static_cast<int>(std::lround(double(i) * dv / steps))),
                             planeAxis);
        }
        requestViewUpdate(false);
        return;
    }
    const bool erase = (m_maskMode == 2);
    const int label = m_labelSelector->value();

    // Pointer events arrive tens of voxels apart on a fast stroke; stamping the brush only
    // where they land leaves gaps, so the segment from the last stamp is walked at half the
    // brush's smallest in-plane radius.
    if (m_lastBrushStamp && m_lastBrushStamp->plane == plane)
    {
        const std::array<double, 3> spacing = brushSpacing();
        const double reach = std::max(1.0, std::min(m_brushRadiusMm / spacing[size_t(axes.first)],
                                                    m_brushRadiusMm / spacing[size_t(axes.second)]));
        const double step = std::max(1.0, reach / 2.0);
        const double du = double(u - m_lastBrushStamp->u);
        const double dv = double(v - m_lastBrushStamp->v);
        const int count = static_cast<int>(std::ceil(std::hypot(du, dv) / step));
        for (int i = 1; i <= count; ++i)
        {
            const double t = double(i) / count;
            applyBrushToMask(centerAt(static_cast<int>(std::lround(m_lastBrushStamp->u + t * du)),
                                      static_cast<int>(std::lround(m_lastBrushStamp->v + t * dv))),
                             axes, m_brushRadiusMm, label, erase);
        }
        if (count == 0)
            applyBrushToMask(centerAt(u, v), axes, m_brushRadiusMm, label, erase);
    }
    else
        applyBrushToMask(centerAt(u, v), axes, m_brushRadiusMm, label, erase);
    m_lastBrushStamp = BrushStamp{plane, u, v};
    requestViewUpdate(false);
}

void ManualSeedSelector::applyBrushToMask(const std::array<int, 3> &center, const std::pair<int, int> &axes,
                                          double radiusMm, int labelValue, bool erase)
{
    const unsigned int imageSX = m_image.getSizeX();
    const unsigned int imageSY = m_image.getSizeY();
    const unsigned int imageSZ = m_image.getSizeZ();
    if (imageSX == 0)
        return;
    // A selected mask may not have been read yet, and painting on the blank
    // buffer below would quietly throw its contents away.
    if (activeMaskPending())
        ensureActiveMaskLoaded();
    if (m_maskData.empty())
    {
        m_maskData.assign(size_t(imageSX) * size_t(imageSY) * size_t(imageSZ), 0);
        m_maskDimX = imageSX;
        m_maskDimY = imageSY;
        m_maskDimZ = imageSZ;
    }

    if (m_maskDimX != imageSX || m_maskDimY != imageSY || m_maskDimZ == 0)
        return;

    if (labelLocked(labelValue))
    {
        reportLockedLabel(labelValue);
        return;
    }
    // Continues the stroke's operation; the mouse release commits it.
    m_maskHistory.begin(erase ? "Erase" : "Brush");

    // The brush is a disc of radiusMm in the view's plane, or a ball through the neighbouring
    // slices, in millimetres: on anisotropic voxels it is an ellipse in voxel units. The
    // centre voxel is always painted, so a radius under one voxel still paints.
    const std::array<double, 3> spacing = brushSpacing();
    const std::array<int, 3> dims{int(imageSX), int(imageSY), int(imageSZ)};
    const int a0 = axes.first;
    const int a1 = axes.second;
    const int an = 3 - a0 - a1;
    std::array<int, 3> reach{};
    for (size_t a = 0; a < 3; ++a)
        reach[a] = static_cast<int>(std::floor(radiusMm / spacing[a] + 1e-9));
    if (!m_brushSphere)
        reach[size_t(an)] = 0;
    const double r2 = radiusMm * radiusMm;
    const size_t maskPlane = size_t(m_maskDimX) * size_t(m_maskDimY);

    std::array<int, 3> d{};
    for (d[size_t(an)] = -reach[size_t(an)]; d[size_t(an)] <= reach[size_t(an)]; ++d[size_t(an)])
        for (d[size_t(a1)] = -reach[size_t(a1)]; d[size_t(a1)] <= reach[size_t(a1)]; ++d[size_t(a1)])
            for (d[size_t(a0)] = -reach[size_t(a0)]; d[size_t(a0)] <= reach[size_t(a0)]; ++d[size_t(a0)])
            {
                double mm2 = 0.0;
                for (size_t a = 0; a < 3; ++a)
                    mm2 += (d[a] * spacing[a]) * (d[a] * spacing[a]);
                if (mm2 > r2 && (d[0] != 0 || d[1] != 0 || d[2] != 0))
                    continue;
                std::array<int, 3> p{};
                bool inside = true;
                for (size_t a = 0; a < 3; ++a)
                {
                    p[a] = center[a] + d[a];
                    inside = inside && p[a] >= 0 && p[a] < dims[a];
                }
                if (!inside)
                    continue;
                const unsigned maskZ = mapDepthIndex(static_cast<unsigned>(p[2]), imageSZ, m_maskDimZ);
                const size_t idx = size_t(p[0]) + size_t(p[1]) * m_maskDimX + size_t(maskZ) * maskPlane;
                if (erase)
                {
                    if (m_maskData[idx] == labelValue)
                        m_maskHistory.write(m_maskData, idx, 0);
                }
                else if (maskWriteAllowed(m_maskData[idx], labelValue, true))
                    m_maskHistory.write(m_maskData, idx, labelValue);
            }
    m_mask3DDirty = true;

    if (!erase)
        noteActiveMaskLabel(labelValue);
}

void ManualSeedSelector::setBrushRadiusMm(double radiusMm)
{
    radiusMm = std::clamp(radiusMm, kBrushRadiusMinMm, kBrushRadiusMaxMm);
    m_brushRadiusMm = radiusMm;
    if (m_brushRadiusSpin && m_brushRadiusSpin->value() != radiusMm)
    {
        QSignalBlocker blocker(m_brushRadiusSpin);
        m_brushRadiusSpin->setValue(radiusMm);
    }
    requestViewUpdate(false); // the outline
}

void ManualSeedSelector::setBrushSphere(bool sphere)
{
    m_brushSphere = sphere;
    if (m_brushSphereCheck && m_brushSphereCheck->isChecked() != sphere)
    {
        QSignalBlocker blocker(m_brushSphereCheck);
        m_brushSphereCheck->setChecked(sphere);
    }
}

void ManualSeedSelector::drawBrushOutline(QPainter &p, float scaleX, float scaleY, SlicePlane plane) const
{
    if (!m_brushHover || m_brushHover->plane != plane || !isMaskTabActive() || m_maskMode == 0 || m_maskMode == 3)
        return;
    const std::array<double, 3> spacing = brushSpacing();
    int au = 0;
    int av = 1;
    if (plane == SlicePlane::Sagittal)
    {
        au = 1;
        av = 2;
    }
    else if (plane == SlicePlane::Coronal)
        av = 2;
    const QPointF centre((m_brushHover->u + 0.5) * scaleX, (m_brushHover->v + 0.5) * scaleY);
    const double rx = std::max(0.5, m_brushRadiusMm / spacing[size_t(au)]) * scaleX;
    const double ry = std::max(0.5, m_brushRadiusMm / spacing[size_t(av)]) * scaleY;
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(255, 255, 255, 200), 1.0, m_maskMode == 2 ? Qt::DashLine : Qt::SolidLine));
    p.drawEllipse(centre, rx, ry);
    p.restore();
}

// =============================================================================
// KEY EVENTS
// =============================================================================

void ManualSeedSelector::keyPressEvent(QKeyEvent *event)
{
    // F11 = toggle fullscreen
    if (event->key() == Qt::Key_F11)
    {
        if (isFullScreen())
            showNormal();
        else
            showFullScreen();
        return;
    }
    // The slice keys never get here: routeSliceKey() takes them first.
    QMainWindow::keyPressEvent(event);
}

bool ManualSeedSelector::pointerOverView() const
{
    const QPoint global = QCursor::pos();
    for (QWidget *view : {static_cast<QWidget *>(m_axialView), static_cast<QWidget *>(m_sagittalView),
                          static_cast<QWidget *>(m_coronalView), static_cast<QWidget *>(m_mask3DView)})
        if (view && view->isVisible() && (view->underMouse() || view->rect().contains(view->mapFromGlobal(global))))
            return true;
    return false;
}

bool ManualSeedSelector::routeSliceKey(QWidget *receiver, QKeyEvent *event)
{
    // Once per key press: at its first receiver, the focus widget or else the window.
    QWidget *focus = QApplication::focusWidget();
    if (receiver != (focus ? focus : this) || receiver->window() != this)
        return false;
    if (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return false;
    bool viewFocused = (!focus || focus == this);
    for (QWidget *view : {static_cast<QWidget *>(m_axialView), static_cast<QWidget *>(m_sagittalView),
                          static_cast<QWidget *>(m_coronalView), static_cast<QWidget *>(m_mask3DView)})
        viewFocused = viewFocused || (view && focus && (focus == view || view->isAncestorOf(focus)));
    // Elsewhere the keys act while the pointer is over a view, unless the focus is a text field.
    if (!viewFocused && (focusTakesText(focus) || !pointerOverView()))
        return false;
    return handleSliceKey(event);
}

bool ManualSeedSelector::handleSliceKey(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_rulerEnabled)
    {
        clearRulerMeasurements();
        requestViewUpdate(true);
        if (m_statusLabel)
            m_statusLabel->setText("Ruler measurements cleared.");
        return true;
    }

    // Escape also dismisses the 3D locate marker.
    if (event->key() == Qt::Key_Escape && m_locatedPoint.valid)
    {
        m_locatedPoint = LocatedPoint{};
        requestViewUpdate(true);
        return true;
    }

    if (!hasImage())
        return false;
    int axial = m_axialSlider->value();
    int sag = m_sagittalSlider->value();
    int cor = m_coronalSlider->value();
    bool handled = true;
    switch (event->key())
    {
    case Qt::Key_W:
        axial = std::min<int>(axial + 1, int(m_image.getSizeZ()) - 1);
        m_axialSlider->setValue(axial);
        break;
    case Qt::Key_S:
        axial = std::max<int>(axial - 1, 0);
        m_axialSlider->setValue(axial);
        break;
    case Qt::Key_D:
        sag = std::min<int>(sag + 1, int(m_image.getSizeX()) - 1);
        m_sagittalSlider->setValue(sag);
        break;
    case Qt::Key_A:
        sag = std::max<int>(sag - 1, 0);
        m_sagittalSlider->setValue(sag);
        break;
    case Qt::Key_E:
        cor = std::min<int>(cor + 1, int(m_image.getSizeY()) - 1);
        m_coronalSlider->setValue(cor);
        break;
    case Qt::Key_Q:
        cor = std::max<int>(cor - 1, 0);
        m_coronalSlider->setValue(cor);
        break;
    case Qt::Key_BracketLeft:
        m_axialSlider->setValue(std::max(0, axial - 1));
        m_sagittalSlider->setValue(std::max(0, sag - 1));
        m_coronalSlider->setValue(std::max(0, cor - 1));
        break;
    case Qt::Key_BracketRight:
        m_axialSlider->setValue(std::min<int>(axial + 1, int(m_image.getSizeZ()) - 1));
        m_sagittalSlider->setValue(std::min<int>(sag + 1, int(m_image.getSizeX()) - 1));
        m_coronalSlider->setValue(std::min<int>(cor + 1, int(m_image.getSizeY()) - 1));
        break;
    default:
        handled = false;
    }
    return handled;
}

bool ManualSeedSelector::eventFilter(QObject *obj, QEvent *event)
{
    if (event->type() == QEvent::KeyPress && obj->isWidgetType() &&
        routeSliceKey(static_cast<QWidget *>(obj), static_cast<QKeyEvent *>(event)))
        return true;
    if (m_maskList && obj == m_maskList->viewport() && event->type() == QEvent::MouseButtonPress)
    {
        QMouseEvent *me = static_cast<QMouseEvent *>(event);
        if (me && me->button() == Qt::LeftButton)
        {
            const QPoint pos = me->position().toPoint();
            if (QListWidgetItem *item = m_maskList->itemAt(pos))
            {
                if (MaskListDelegate::eyeRect(m_maskList->visualItemRect(item)).contains(pos))
                {
                    // The eye is not a selection: consuming the press keeps the
                    // click from also making this the mask being edited.
                    toggleMaskVisible(item->data(kPathRole).toString());
                    return true;
                }
            }
        }
    }

    if (obj == (m_niftiList ? m_niftiList->viewport() : nullptr) && event->type() == QEvent::MouseButtonPress)
    {
        QMouseEvent *me = static_cast<QMouseEvent *>(event);
        if (me && me->button() == Qt::RightButton)
        {
            QListWidgetItem *item = m_niftiList ? m_niftiList->itemAt(me->pos()) : nullptr;
            if (!item)
                return true; // consume right-click and keep current viewer image

            QString path = item->data(Qt::UserRole).toString().trimmed();
            if (path.isEmpty() && m_niftiList)
            {
                const int row = m_niftiList->row(item);
                if (row >= 0 && row < static_cast<int>(m_images.size()))
                    path = QString::fromStdString(m_images[static_cast<size_t>(row)].imagePath);
            }
            path = QFileInfo(path).absoluteFilePath();
            if (path.isEmpty())
                return true;

            QMenu menu(this);
            QAction *copyPathAction = menu.addAction("Copy Path");
            QAction *revealPathAction = menu.addAction("Reveal File in Explorer");
            QAction *selectedAction = menu.exec(m_niftiList->viewport()->mapToGlobal(me->pos()));
            if (selectedAction == copyPathAction)
            {
                QApplication::clipboard()->setText(path);
                if (m_statusLabel)
                    m_statusLabel->setText(QString("Copied path: %1").arg(path));
            }
            else if (selectedAction == revealPathAction)
            {
                QString openedPath;
                QString errorMessage;
                if (revealPathInFileManager(path, &openedPath, &errorMessage))
                {
                    if (m_statusLabel)
                    {
                        const QString shownPath = openedPath.isEmpty() ? path : openedPath;
                        m_statusLabel->setText(QString("Opened in file explorer: %1").arg(shownPath));
                    }
                }
                else
                {
                    QMessageBox::warning(this,
                                         "Reveal File in Explorer",
                                         errorMessage.isEmpty()
                                             ? QString("Failed to open the file explorer for:\n%1").arg(path)
                                             : QString("%1\n\nPath:\n%2").arg(errorMessage, path));
                }
            }
            return true; // prevent selection change on right-click
        }
    }

    return QMainWindow::eventFilter(obj, event);
}
QColor ManualSeedSelector::getColorForImageIndex(int index)
{
    // Generate distinct colors for each image
    static const QColor colors[] = {
        QColor(100, 180, 255), // Light blue
        QColor(255, 150, 100), // Orange
        QColor(150, 255, 150), // Light green
        QColor(255, 100, 255), // Magenta
        QColor(255, 255, 100), // Yellow
        QColor(150, 150, 255), // Purple
        QColor(100, 255, 255), // Cyan
        QColor(255, 150, 150), // Pink
    };
    return colors[index % 8];
}

namespace
{
// Where a list was scrolled to, kept across a rebuild. Clearing a QListWidget
// throws the scroll offset away, so without this a long mask list snaps back to
// its first rows every time one row changes state — an eye toggled two hundred
// rows down would take the view with it.
struct ListScrollAnchor
{
    QString path;        ///< row at the top of the viewport; empty means don't restore
    int row = -1;        ///< where that row sat, so an unchanged list restores exactly
    int scrollValue = 0; ///< the scrollbar's own units, item or pixel
};

ListScrollAnchor captureScrollAnchor(QListWidget *list)
{
    ListScrollAnchor anchor;
    if (!list)
        return anchor;
    anchor.scrollValue = list->verticalScrollBar()->value();
    if (QListWidgetItem *top = list->itemAt(0, 0))
    {
        anchor.path = top->data(kPathRole).toString();
        anchor.row = list->row(top);
    }
    return anchor;
}

void restoreScrollAnchor(QListWidget *list, const ListScrollAnchor &anchor)
{
    if (!list || anchor.path.isEmpty())
        return;
    for (int row = 0; row < list->count(); ++row)
    {
        QListWidgetItem *item = list->item(row);
        if (item->data(kPathRole).toString() != anchor.path)
            continue;
        // scrollToItem() settles the layout the rebuild left pending, so the
        // scrollbar range is real before the exact offset goes back on top of
        // it. The offset only means the same thing if the row did not move.
        list->scrollToItem(item, QAbstractItemView::PositionAtTop);
        if (row == anchor.row)
            list->verticalScrollBar()->setValue(anchor.scrollValue);
        return;
    }
    // The anchor row is gone (another image, another mask set): top is right.
}
} // namespace

void ManualSeedSelector::commitMaskEdit()
{
    m_lastBrushStamp.reset();
    if (m_maskHistory.hasOpenOperation())
    {
        if (m_maskHistory.commit())
            applyMaskLabelDelta(m_maskHistory.lastLabelDelta());
        updateMaskUndoControls();
    }
}

bool ManualSeedSelector::undoMaskEdit()
{
    commitMaskEdit();
    const std::string name = m_maskHistory.undoName();
    if (!m_maskHistory.undo(m_maskData))
    {
        if (m_statusLabel)
            m_statusLabel->setText(m_maskHistory.canUndo() ? "Undo refused: the mask buffer does not match its history."
                                                           : "Nothing to undo.");
        updateMaskUndoControls();
        return false;
    }
    afterMaskReplay("Undid", name);
    return true;
}

bool ManualSeedSelector::redoMaskEdit()
{
    commitMaskEdit();
    const std::string name = m_maskHistory.redoName();
    if (!m_maskHistory.redo(m_maskData))
    {
        if (m_statusLabel)
            m_statusLabel->setText(m_maskHistory.canRedo() ? "Redo refused: the mask buffer does not match its history."
                                                           : "Nothing to redo.");
        updateMaskUndoControls();
        return false;
    }
    afterMaskReplay("Redid", name);
    return true;
}

void ManualSeedSelector::afterMaskReplay(const QString &verb, const std::string &name)
{
    m_mask3DDirty = true;
    applyMaskLabelDelta(m_maskHistory.lastLabelDelta()); // a label can come back or go
    updateViews();
    updateMaskUndoControls();
    if (m_statusLabel)
        m_statusLabel->setText(QString("%1 %2 (%3 voxel(s)).")
                                   .arg(verb, QString::fromStdString(name))
                                   .arg(m_maskHistory.lastReplayedVoxels()));
}

void ManualSeedSelector::updateMaskUndoControls()
{
    const auto describe = [](const QString &verb, const std::string &name, const QString &keys)
    {
        return name.empty() ? QString("Nothing to %1").arg(verb.toLower())
                            : QString("%1 %2 (%3)").arg(verb, QString::fromStdString(name), keys);
    };
    // Called on every view update, so a control is only touched when its state changed.
    const auto apply = [](QPushButton *button, bool enabled, const QString &tip)
    {
        if (!button)
            return;
        if (button->isEnabled() != enabled)
            button->setEnabled(enabled);
        if (button->toolTip() != tip)
            button->setToolTip(tip);
    };
    apply(m_btnMaskUndo, m_maskHistory.canUndo(), describe("Undo", m_maskHistory.undoName(), "Ctrl+Z"));
    apply(m_btnMaskRedo, m_maskHistory.canRedo(),
          describe("Redo", m_maskHistory.redoName(), "Ctrl+Shift+Z or Ctrl+Y"));
}

void ManualSeedSelector::syncMaskListSelection()
{
    if (!m_maskList)
        return;
    const std::string &path = m_pendingActiveMaskPath.empty() ? m_loadedMaskPath : m_pendingActiveMaskPath;
    const QString key = path.empty() ? QString() : QDir::cleanPath(QString::fromStdString(path));
    int row = -1;
    for (int i = 0; !key.isEmpty() && row < 0 && i < m_maskList->count(); ++i)
        if (QDir::cleanPath(m_maskList->item(i)->data(kPathRole).toString()) == key)
            row = i;
    const bool selectedOnly = m_maskList->selectedItems().size() == (row >= 0 ? 1 : 0);
    if (m_maskList->currentRow() == row && selectedOnly)
        return;
    QSignalBlocker blocker(m_maskList);
    if (row >= 0)
        m_maskList->setCurrentRow(row);
    else
    {
        m_maskList->clearSelection();
        m_maskList->setCurrentRow(-1);
    }
}

void ManualSeedSelector::updateEditedMaskLabel()
{
    if (!m_editedMaskLabel)
        return;
    const std::string &path = m_pendingActiveMaskPath.empty() ? m_loadedMaskPath : m_pendingActiveMaskPath;
    const bool listedMasks = m_maskList && m_maskList->count() > 0;
    QString text;
    bool warn = false;
    if (!path.empty())
    {
        const QString file = QString::fromStdString(path);
        text = QString("Editing: %1").arg(displayNameForPath(file, QFileInfo(file).fileName()));
    }
    else if (!hasImage())
        text = QString();
    else if (listedMasks)
    {
        // The trap: a mask is on screen, but the strokes go to another one nobody sees listed.
        warn = true;
        text = m_maskData.empty()
                   ? QString("No listed mask is edited: drawing starts a new mask with no file. Click a mask's "
                             "name in Masks to edit it.")
                   : QString("Editing a mask with no file, not one of the listed masks. Click a mask's name in "
                             "Masks to edit it; Save Mask keeps this one.");
    }
    else
        text = m_maskData.empty() ? QString("Drawing starts a new mask with no file.")
                                  : QString("Editing a new mask with no file; Save Mask keeps it.");
    if (m_editedMaskLabel->text() == text)
        return;
    m_editedMaskLabel->setText(text);
    m_editedMaskLabel->setToolTip(path.empty() ? text : QString::fromStdString(path));
    m_editedMaskLabel->setStyleSheet(QString("color: %1;").arg(warn ? Theme::kFlag : Theme::kInk3));
}

bool ManualSeedSelector::hasUnsavedMaskEdits() const
{
    if (m_maskHistory.isDirty())
        return true;
    for (const MaskLayer &layer : m_maskLayers)
    {
        if (layer.history.isDirty())
            return true;
    }
    return false;
}

bool ManualSeedSelector::editedMaskReleaseDrops() const
{
    if (m_loadedMaskPath.empty())
        return true;
    const MaskLayer *layer = findMaskLayer(QString::fromStdString(m_loadedMaskPath));
    return !layer || !layer->visible;
}

bool ManualSeedSelector::confirmMaskEditLoss(const QString &action, const MaskEditLoss &loss)
{
    commitMaskEdit(); // a stroke in progress is an edit too
    const QString editedPath = QString::fromStdString(m_loadedMaskPath);
    const QString lostPath = loss.path.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(loss.path).absoluteFilePath());

    QStringList layerPaths;
    for (const MaskLayer &layer : m_maskLayers)
    {
        if (!layer.history.isDirty() || layer.path.isEmpty() || layer.path == editedPath)
            continue;
        if (loss.everything || layer.path == lostPath)
            layerPaths << layer.path;
    }
    bool edited = false;
    if (m_maskHistory.isDirty() && !activeMaskPending())
    {
        edited = loss.everything || (loss.releasesEdited && editedMaskReleaseDrops()) ||
                 (!lostPath.isEmpty() && lostPath == editedPath) ||
                 // Saving a drawn mask goes through the edited buffer, which it releases.
                 (!layerPaths.isEmpty() && editedMaskReleaseDrops());
    }
    if (!edited && layerPaths.isEmpty())
        return true;

    QStringList names;
    if (edited)
        names << (editedPath.isEmpty() ? QString("the mask painted on this image (no file yet)")
                                       : QFileInfo(editedPath).fileName());
    for (const QString &path : layerPaths)
        names << QFileInfo(path).fileName();

    const UnsavedEditsChoice choice = m_unsavedEditsPrompt ? m_unsavedEditsPrompt(action, names)
                                                           : askUnsavedMaskEdits(action, names);
    if (choice == UnsavedEditsChoice::Cancel)
    {
        if (m_statusLabel)
            m_statusLabel->setText(QString("%1 cancelled: unsaved mask edits kept.").arg(action));
        return false;
    }
    if (choice == UnsavedEditsChoice::Discard)
    {
        // The user has let them go; the action that follows must not ask again, even
        // when it completes later (a background image read).
        if (edited)
        {
            m_maskHistory.markSaved();
            forgetSessionAutosave(editedPath);
        }
        for (MaskLayer &layer : m_maskLayers)
        {
            if (layerPaths.contains(layer.path))
            {
                layer.history.markSaved();
                forgetSessionAutosave(layer.path);
            }
        }
        updateMaskUndoControls();
        return true;
    }
    return saveMaskEditsBeforeLoss(edited, layerPaths);
}

bool ManualSeedSelector::saveMaskEditsBeforeLoss(bool edited, const QStringList &layerPaths)
{
    if (edited)
    {
        if (m_loadedMaskPath.empty())
        {
            if (!saveMaskToFile())
                return false;
        }
        else
        {
            QString error;
            if (!saveActiveMaskTo(m_loadedMaskPath, &error))
            {
                QMessageBox::critical(this, "Save Mask", error);
                return false;
            }
        }
    }
    if (layerPaths.isEmpty())
        return true;

    // A drawn mask is written through the edited buffer: edit it, save it, move on, and
    // edit the first mask again at the end.
    const QString previous = QString::fromStdString(m_loadedMaskPath);
    bool ok = true;
    for (const QString &path : layerPaths)
    {
        switchActiveMask(path);
        QString error;
        if (!saveActiveMaskTo(path.toStdString(), &error))
        {
            QMessageBox::critical(this, "Save Mask", error);
            ok = false;
            break;
        }
    }
    if (!previous.isEmpty())
        switchActiveMask(previous);
    updateMaskUndoControls();
    return ok;
}

ManualSeedSelector::UnsavedEditsChoice ManualSeedSelector::askUnsavedMaskEdits(const QString &action,
                                                                               const QStringList &masks)
{
    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle("Unsaved mask edits");
    box.setText(QString("%1 would discard unsaved mask edits.").arg(action));
    box.setInformativeText(QString("Not saved: %1.\n\nSave them first?").arg(masks.join(", ")));
    box.setStandardButtons(QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    box.setDefaultButton(QMessageBox::Save);
    box.setEscapeButton(QMessageBox::Cancel);
    switch (box.exec())
    {
    case QMessageBox::Save:
        return UnsavedEditsChoice::Save;
    case QMessageBox::Discard:
        return UnsavedEditsChoice::Discard;
    default:
        return UnsavedEditsChoice::Cancel;
    }
}

void ManualSeedSelector::waitForAutosave()
{
    if (m_autosaveWorker.joinable())
        m_autosaveWorker.join();
}

void ManualSeedSelector::forgetSessionAutosave(const QString &maskPath)
{
    const QString imagePath = QString::fromStdString(m_path);
    const QString pair = imagePath + QLatin1Char('\n') + maskPath;
    if (!m_sessionAutosaves.contains(pair))
        return;
    waitForAutosave();
    mask_autosave::remove(imagePath, maskPath);
    m_sessionAutosaves.remove(pair);
}

void ManualSeedSelector::noteMaskSaved()
{
    m_maskHistory.markSaved();
    updateMaskUndoControls();
    // Whoever wrote it, a copy of this mask is now older than its file.
    waitForAutosave();
    const QString imagePath = QString::fromStdString(m_path);
    const QString maskPath = QString::fromStdString(m_loadedMaskPath);
    mask_autosave::remove(imagePath, maskPath);
    m_sessionAutosaves.remove(imagePath + QLatin1Char('\n') + maskPath);
}

void ManualSeedSelector::autosaveTick()
{
    if (!hasImage() || m_autosaveBusy.load() || m_maskHistory.hasOpenOperation() || activeMaskPending())
        return;
    const QString maskPath = QString::fromStdString(m_loadedMaskPath);
    if (!m_maskHistory.isDirty() || m_maskData.empty())
    {
        forgetSessionAutosave(maskPath); // back to its file, by undo
        return;
    }
    waitForAutosave();
    const QString imagePath = QString::fromStdString(m_path);
    // The copy is taken here, a byte a voxel; only the compression and the write leave the thread.
    auto snapshot = std::make_shared<mask_autosave::Snapshot>(
        mask_autosave::takeSnapshot(imagePath, maskPath, m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}));
    m_sessionAutosaves.insert(imagePath + QLatin1Char('\n') + maskPath);
    m_autosaveBusy.store(true);
    m_autosaveWorker = std::thread([this, snapshot]()
                                   {
        QString error;
        const bool ok = mask_autosave::write(*snapshot, &error);
        m_autosaveBusy.store(false);
        if (!ok)
            QMetaObject::invokeMethod(this, [this, error]()
                                      {
                if (m_statusLabel)
                    m_statusLabel->setText(QString("Autosave failed: %1").arg(error)); }, Qt::QueuedConnection); });
}

void ManualSeedSelector::setMaskAutosaveInterval(int milliseconds)
{
    if (!m_autosaveTimer)
        return;
    if (milliseconds <= 0)
    {
        m_autosaveTimer->stop();
        return;
    }
    m_autosaveTimer->start(milliseconds);
}

bool ManualSeedSelector::autosaveMaskNow()
{
    commitMaskEdit();
    if (!hasImage() || activeMaskPending() || !m_maskHistory.isDirty() || m_maskData.empty())
        return false;
    waitForAutosave();
    const QString imagePath = QString::fromStdString(m_path);
    const QString maskPath = QString::fromStdString(m_loadedMaskPath);
    m_sessionAutosaves.insert(imagePath + QLatin1Char('\n') + maskPath);
    QString error;
    const bool ok = mask_autosave::write(
        mask_autosave::takeSnapshot(imagePath, maskPath, m_maskData, {m_maskDimX, m_maskDimY, m_maskDimZ}), &error);
    if (!ok && m_statusLabel)
        m_statusLabel->setText(QString("Autosave failed: %1").arg(error));
    return ok;
}

bool ManualSeedSelector::offerMaskAutosaves()
{
    if (!hasImage())
        return false;
    for (const mask_autosave::Entry &entry : mask_autosave::findForImage(QString::fromStdString(m_path)))
    {
        const QString name = entry.maskPath.isEmpty() ? QString("the mask painted without a file")
                                                      : QFileInfo(entry.maskPath).fileName();
        // A copy without a file is restored in place of the mask being edited, not on top of it.
        const std::string &edited = m_pendingActiveMaskPath.empty() ? m_loadedMaskPath : m_pendingActiveMaskPath;
        const QString replaces = (entry.maskPath.isEmpty() && !edited.empty())
                                     ? QFileInfo(QString::fromStdString(edited)).fileName()
                                     : QString();
        const AutosaveChoice choice = m_autosavePrompt ? m_autosavePrompt(name, entry.savedAt)
                                                       : askRestoreAutosave(name, entry.savedAt, replaces);
        if (choice == AutosaveChoice::Later)
            continue;
        if (choice == AutosaveChoice::Discard)
        {
            mask_autosave::remove(entry.imagePath, entry.maskPath);
            continue;
        }
        if (restoreMaskAutosave(entry))
            return true;
    }
    return false;
}

bool ManualSeedSelector::restoreMaskAutosave(const mask_autosave::Entry &entry)
{
    std::vector<int> labels;
    QString error;
    if (!mask_autosave::read(entry, labels, &error))
    {
        if (m_statusLabel)
            m_statusLabel->setText(QString("Autosave not restored: %1").arg(error));
        return false;
    }
    const QString name = entry.maskPath.isEmpty() ? QString("a mask painted without a file")
                                                  : QFileInfo(entry.maskPath).fileName();

    if (!entry.maskPath.isEmpty() && QFileInfo::exists(entry.maskPath))
    {
        // On top of the file, as one undoable step, so undo shows what the file holds.
        if (!loadMaskFromFile(entry.maskPath.toStdString()))
            return false;
        if (m_maskData.size() != labels.size())
        {
            if (m_statusLabel)
                m_statusLabel->setText(QString("Autosave not restored: %1 is no longer the size of its copy.").arg(name));
            return false;
        }
        m_maskHistory.begin("Restore autosave");
        for (std::size_t i = 0; i < labels.size(); ++i)
            m_maskHistory.write(m_maskData, i, labels[i]);
        m_maskHistory.commit();
    }
    else
    {
        if (entry.dims[0] != m_image.getSizeX() || entry.dims[1] != m_image.getSizeY() ||
            entry.dims[2] != m_image.getSizeZ())
        {
            if (m_statusLabel)
                m_statusLabel->setText("Autosave not restored: it is not the size of the image.");
            return false;
        }
        MaskEditLoss loss;
        loss.releasesEdited = true;
        if (!confirmMaskEditLoss("Restoring the autosave", loss))
            return false;
        releaseActiveMaskLayer();
        m_loadedMaskPath.clear();
        m_pendingActiveMaskPath.clear();
        m_unsavedMaskStyle = MaskLayer();
        m_maskData = std::move(labels);
        m_maskDimX = entry.dims[0];
        m_maskDimY = entry.dims[1];
        m_maskDimZ = entry.dims[2];
        m_maskSpacingX = m_image.getSpacingX();
        m_maskSpacingY = m_image.getSpacingY();
        m_maskSpacingZ = m_image.getSpacingZ();
        m_maskHistory.reset(false); // in no file
    }

    setActiveMaskVisible();
    m_mask3DDirty = true;
    rebuildMaskLabelFilter();
    updateViews();
    if (m_statusLabel)
        m_statusLabel->setText(QString("Restored the autosave of %1 from %2: unsaved until Save Mask.")
                                   .arg(name, entry.savedAt.toString("yyyy-MM-dd HH:mm")));
    return true;
}

ManualSeedSelector::AutosaveChoice ManualSeedSelector::askRestoreAutosave(const QString &mask, const QDateTime &savedAt,
                                                                          const QString &replaces)
{
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle("Restore autosave");
    box.setText(QString("Unsaved edits of %1 were autosaved on %2 and never saved.")
                    .arg(mask, savedAt.toString("yyyy-MM-dd HH:mm")));
    if (replaces.isEmpty())
        box.setInformativeText("Restore them as unsaved edits, discard them, or decide when this image is next opened?");
    else
        box.setInformativeText(QString("Restoring makes that mask the one you edit, in place of %1, which then stays on "
                                       "screen only. Restore, discard them, or decide when this image is next opened?")
                                   .arg(replaces));
    QPushButton *restore = box.addButton("Restore", QMessageBox::AcceptRole);
    QPushButton *discard = box.addButton("Discard", QMessageBox::DestructiveRole);
    QPushButton *later = box.addButton("Later", QMessageBox::RejectRole);
    // Enter must not swap out a mask that was opened on purpose.
    box.setDefaultButton(replaces.isEmpty() ? restore : later);
    box.setEscapeButton(later);
    box.exec();
    if (box.clickedButton() == restore)
        return AutosaveChoice::Restore;
    if (box.clickedButton() == discard)
        return AutosaveChoice::Discard;
    return AutosaveChoice::Later;
}

void ManualSeedSelector::updateMaskSeedLists()
{
    // Rebuilding rows is not a scroll. Remember what each list was looking at
    // so a redraw for a new state — an eye toggled, a row selected — leaves the
    // view where the user put it.
    const ListScrollAnchor maskAnchor = captureScrollAnchor(m_maskList);
    const ListScrollAnchor seedAnchor = captureScrollAnchor(m_seedList);

    // Clear lists
    m_maskList->clear();
    m_seedList->clear();
    const QString activeMaskPath = QDir::cleanPath(QFileInfo(QString::fromStdString(m_loadedMaskPath)).absoluteFilePath());
    int activeMaskRow = -1;

    auto appendMaskItem = [this, &activeMaskPath, &activeMaskRow](const std::string &maskPath, const QColor &color, int sourceImageIndex, bool markAsGlobal)
    {
        const QString absolutePath = QFileInfo(QString::fromStdString(maskPath)).absoluteFilePath();
        const QString fileName = QFileInfo(absolutePath).fileName();
        const QString displayName = displayNameForPath(absolutePath, fileName);
        const int rowNumber = m_maskList->count() + 1;
        const QString baseLabel = markAsGlobal ? QString("%1 [global]").arg(displayName) : displayName;
        const QString label = QString("%1. %2").arg(rowNumber).arg(baseLabel);
        QListWidgetItem *item = new QListWidgetItem(label);
        item->setForeground(QBrush(color));
        item->setData(kPathRole, absolutePath);
        item->setData(kMaskSourceImageRole, sourceImageIndex);
        item->setData(kMaskVisibilityRole, static_cast<int>(maskVisibilityForPath(absolutePath)));
        QVariantList swatch;
        if (const MaskLayer *layer = findMaskLayer(absolutePath))
        {
            for (const QColor &swatchColor : layer->swatchColors())
                swatch.append(swatchColor);
        }
        item->setData(kMaskSwatchRole, swatch);
        m_maskList->addItem(item);
        const int row = m_maskList->count() - 1;
        if (!activeMaskPath.isEmpty() && activeMaskRow < 0 && QDir::cleanPath(absolutePath) == activeMaskPath)
            activeMaskRow = row;
    };

    if (m_currentImageIndex >= 0 && m_currentImageIndex < static_cast<int>(m_images.size()))
    {
        const ImageData &currentImage = m_images[m_currentImageIndex];
        const QColor color = currentImage.color;

        for (const std::string &maskPath : currentImage.maskPaths)
            appendMaskItem(maskPath, color, m_currentImageIndex, false);

        for (const auto &seedPath : currentImage.seedPaths)
        {
            const int rowNumber = m_seedList->count() + 1;
            const QString absoluteSeedPath = QFileInfo(QString::fromStdString(seedPath)).absoluteFilePath();
            const QString filename = QFileInfo(absoluteSeedPath).fileName();
            const QString seedDisplay = displayNameForPath(absoluteSeedPath, filename.isEmpty() ? absoluteSeedPath : filename);
            QListWidgetItem *item = new QListWidgetItem(QString("%1. %2").arg(rowNumber).arg(seedDisplay));
            item->setForeground(QBrush(color));
            item->setData(Qt::UserRole, absoluteSeedPath);
            m_seedList->addItem(item);
        }
    }

    for (const std::string &maskPath : m_unassignedMaskPaths)
        appendMaskItem(maskPath, QColor(200, 200, 200), -1, m_currentImageIndex >= 0);

    if (activeMaskRow >= 0)
        m_maskList->setCurrentRow(activeMaskRow);
    updateEditedMaskLabel();

    // An empty buffer with a mask still pending is not an empty mask, so the
    // anatomy auto-merge must not treat it as a free slot.
    if (m_maskData.empty() && !activeMaskPending() && hasImage())
    {
        QString autoLoadSummary;
        if (autoLoadAnatomyMasksForCurrentImage(&autoLoadSummary) && m_statusLabel && !autoLoadSummary.isEmpty())
            m_statusLabel->setText(autoLoadSummary);
    }

    // Last, so it outlives both the scroll that setCurrentRow() does to reveal
    // the active mask and any rebuild the auto-merge above triggered.
    restoreScrollAnchor(m_maskList, maskAnchor);
    restoreScrollAnchor(m_seedList, seedAnchor);
}
