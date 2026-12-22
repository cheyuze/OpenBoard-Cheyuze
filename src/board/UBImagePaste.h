// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class UBBoardController;
class QMimeData;
class QPointF;
class QRectF;

namespace UBImagePaste
{
QRectF visibleBoard(UBBoardController* board);
// Only clipboard pastes use quick placement. A drop already has an explicit
// destination and document/background imports have their own sizing rules.
bool handle(UBBoardController* board, const QMimeData* mime, const QPointF& anchor);
}
