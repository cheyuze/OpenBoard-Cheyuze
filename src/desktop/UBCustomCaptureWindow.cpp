/*
 * Copyright (C) 2015-2022 Département de l'Instruction Publique (DIP-SEM)
 *
 * Copyright (C) 2013 Open Education Foundation
 *
 * Copyright (C) 2010-2013 Groupement d'Intérêt Public pour
 * l'Education Numérique en Afrique (GIP ENA)
 *
 * This file is part of OpenBoard.
 *
 * OpenBoard is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3 of the License,
 * with a specific linking exception for the OpenSSL project's
 * "OpenSSL" library (or with modified versions of it that use the
 * same license as the "OpenSSL" library).
 *
 * OpenBoard is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with OpenBoard. If not, see <http://www.gnu.org/licenses/>.
 */



#include <QApplication>
#include <QStyle>

#include "UBCustomCaptureWindow.h"

#include "core/UBApplication.h"
#include "core/UBDisplayManager.h"

#include "frameworks/UBPlatformUtils.h"
#include "gui/UBRubberBand.h"

#include "core/memcheck.h"

UBCustomCaptureWindow::UBCustomCaptureWindow(QWidget *parent)
    : QDialog(parent, Qt::FramelessWindowHint | Qt::Window | Qt::WindowStaysOnTopHint)
    , mSelectionBand(0)
    , mRubberBandStyle(0)
    , mOrigin(0,0)
    , mIsSelecting(false)
{
    setCursor(Qt::CrossCursor);
    setWindowOpacity(0.0);
}


UBCustomCaptureWindow::~UBCustomCaptureWindow()
{
    delete mSelectionBand;
    delete mRubberBandStyle;
}


QPixmap UBCustomCaptureWindow::getSelectedPixmap()
{
    if (mSelectionBand)
    {
        QRect r = mSelectionBand->geometry();
        return mWholeScreenPixmap.copy( r.x()       *mWholeScreenPixmap.devicePixelRatio(),
                                        r.y()       *mWholeScreenPixmap.devicePixelRatio(),
                                        r.width()   *mWholeScreenPixmap.devicePixelRatio(),
                                        r.height()  *mWholeScreenPixmap.devicePixelRatio());
    }
    else
    {
        return QPixmap();
    }
}

QRect UBCustomCaptureWindow::selectedRect() const
{
    return mSelectionBand ? mSelectionBand->geometry().normalized() : QRect();
}


int UBCustomCaptureWindow::execute(const QPixmap &pScreenPixmap)
{
    mWholeScreenPixmap = pScreenPixmap;

    // necessary so that changing geometry really affects the widget
    showNormal();
    const auto geo = UBApplication::displayManager->screenGeometry(ScreenRole::Desktop);
    setGeometry(geo);

    // for some Qt versions it is also necessary to do explicit move and resize
    move(geo.topLeft());
    resize(geo.size());

    this->show();
    setWindowOpacity(1.0);

    return exec();
}


void UBCustomCaptureWindow::mouseMoveEvent ( QMouseEvent * event )
{
    updateSelection(event->pos());
    event->accept();
}


void UBCustomCaptureWindow::mousePressEvent ( QMouseEvent * event )
{
    if (event->button() != Qt::LeftButton)
        return QDialog::mousePressEvent(event);
    beginSelection(event->pos());
    event->accept();
}


void UBCustomCaptureWindow::mouseReleaseEvent ( QMouseEvent * event )
{
    if (event->button() != Qt::LeftButton)
        return QDialog::mouseReleaseEvent(event);
    finishSelection(event->pos());
    event->accept();
}

void UBCustomCaptureWindow::tabletEvent(QTabletEvent *event)
{
    // Do not rely on a tablet driver synthesizing mouse events to finish a
    // modal drag. Consume the complete pen gesture here, including pen-up.
    switch (event->type())
    {
    case QEvent::TabletPress:
        if (event->button() != Qt::LeftButton)
            return event->ignore();
        beginSelection(event->pos());
        break;
    case QEvent::TabletMove:
        updateSelection(event->pos());
        break;
    case QEvent::TabletRelease:
        if (event->button() != Qt::LeftButton)
            return event->ignore();
        finishSelection(event->pos());
        break;
    default:
        return event->ignore();
    }
    event->accept();
}

void UBCustomCaptureWindow::beginSelection(const QPoint &position)
{
    if (mIsSelecting)
        return;
    mIsSelecting = true;
    mOrigin = position;
    if (!mSelectionBand)
    {
        mSelectionBand = new UBRubberBand(QRubberBand::Rectangle, this);
        // This band is only an indicator for the active drag; it must not
        // intercept the pointer release with its own resizing behavior.
        mSelectionBand->setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    mSelectionBand->setGeometry(QRect(mOrigin, QSize()));
    mSelectionBand->show();
}

void UBCustomCaptureWindow::updateSelection(const QPoint &position)
{
    if (mIsSelecting)
        mSelectionBand->setGeometry(QRect(mOrigin, position).normalized().intersected(rect()));
}

void UBCustomCaptureWindow::finishSelection(const QPoint &position)
{
    if (!mIsSelecting)
        return;
    updateSelection(position);
    mIsSelecting = false;
    mSelectionBand->hide();
    if (mSelectionBand->width() >= 6 && mSelectionBand->height() >= 6)
        accept();
}


void UBCustomCaptureWindow::keyPressEvent ( QKeyEvent * event )
{
    if (event->key() == Qt::Key_Escape)
    {
        mIsSelecting = false;

        if (mSelectionBand)
        {
            mSelectionBand->hide();
        }

        event->accept();
        reject();
    }
}


void UBCustomCaptureWindow::showEvent ( QShowEvent * event )
{
    Q_UNUSED(event);
}

void UBCustomCaptureWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.drawPixmap(0,0, mWholeScreenPixmap);

    painter.setRenderHint(QPainter::Antialiasing);
    const QRect hintRect((width() - 360) / 2, 24, 360, 48);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(15, 23, 42, 220));
    painter.drawRoundedRect(hintRect, 12, 12);
    painter.setPen(Qt::white);
    QFont hintFont = painter.font();
    hintFont.setPixelSize(16);
    hintFont.setBold(true);
    painter.setFont(hintFont);
    painter.drawText(hintRect, Qt::AlignCenter, QStringLiteral("拖动选择录制区域，按 Esc 取消"));
}
