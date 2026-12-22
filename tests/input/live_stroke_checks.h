// Read pixels already presented by the offscreen platform. Rendering the
// viewport here would hide missing paint updates while a stroke is active.
#include <QBackingStore>

static QImage liveInkPixels(QWidget *port, QRect area)
{
    auto *store = port->window()->backingStore();
    if (!store || store->paintDevice()->devType() != QInternal::Image)
        throw std::runtime_error("requires isolated image backing store");
    const auto &frame = *static_cast<const QImage *>(store->paintDevice());
    const qreal ratio = frame.devicePixelRatio();
    const QPoint origin = port->mapTo(port->window(),area.topLeft());
    const QRect pixels(origin*ratio, area.size()*ratio);
    if (!frame.rect().contains(pixels))
        throw std::runtime_error("stroke sample outside test canvas");
    return frame.copy(pixels);
}

static int missingInk(const QImage &strip)
{
    int missing = 0;
    for (int x=0; x<strip.width(); ++x) {
        bool seen = false;
        for (int y=0; y<strip.height() && !seen; ++y) {
            const auto color = strip.pixelColor(x,y);
            seen = color.red() - color.green() > 22;
        }
        if (!seen) ++missing;
    }
    return missing;
}

// Some drivers coalesce or skip a burst of small paint events. Exercise
// partial presentation loss without dropping any input or changing scene data.
class InkPaintDelay : public QObject {
public:
    bool holding = false;
    int skipped = 0;
    bool eventFilter(QObject *, QEvent *e) override
    {
        if (holding && e->type()==QEvent::Paint) {
            ++skipped;
            return true;
        }
        return false;
    }
};

static void movingInkChecks(UBBoardController *board)
{
    auto *tools = UBDrawingController::drawingController();
    auto *view = board->controlView();
    auto *port = view->viewport();
    auto *window = port->window()->windowHandle();
    auto *stack = UBApplication::undoStack.data();
    port->window()->activateWindow();
    view->setFocus();
    tools->setStylusTool(UBStylusTool::Pen);
    tools->setPenColor(false, QColor(180,0,0),1);
    tools->setColorIndex(1);
    settle();
    const bool delay = qEnvironmentVariable("OPENBOARD_AUDIT_CASE")=="inkdelay";
    InkPaintDelay filter;
    if (delay) port->installEventFilter(&filter);
    int dropped = 0, afterSkip = 0, blockedSamples = 0;
    QRandomGenerator rng(107);
    int missing = 0, misses = 0, frames = 0, count = 0;
    for (int i=0; i<(delay ? 12 : 36); i++) {
        const qreal zoom = QList<qreal>{.1,.5,.86,1.,1.5,2.5}[i%6];
        view->setTransform(QTransform::fromScale(zoom,zoom));
        view->centerOn(i%2 ? QPointF(2360,-1540) : QPointF());
        tools->setLineWidthValue(i%3==1 ? 3 : 12);
        settle();
        const int initial = stack->index();
        const int length = qRound(464./port->devicePixelRatioF());
        const QPoint offset(port->width()/2-length/2,port->height()/2-60+i*3);
        auto send = [&](QEvent::Type kind,int x,int dy) {
            const QPoint global = port->mapToGlobal(offset+QPoint(x,dy));
            QMouseEvent event(kind,window->mapFromGlobal(global),global,
                    kind==QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                    kind==QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(window,&event);
        };
        send(QEvent::MouseButtonPress,0,0);
        int x=0, y=0;
        while (x<length) {
            x=qMin(length,x+1+int(rng.bounded(i%12+2)));
            y=x<length/5 ? 0 : x<length*4/5 ? -1 : x*12/length-10;
            if (delay)
                filter.holding = (x>69 && x<106) || (x>143 && x<168) || (x>213 && x<240);
            send(QEvent::MouseMove,x,y);
            ++count;
            if (count%13==0) settle();
            if (x<25) continue;
            const auto strip = liveInkPixels(port,QRect(offset+QPoint(3,-8),QSize(x-9,17)));
            const int gaps = missingInk(strip);
            ++frames;
            if (filter.holding) ++blockedSamples;
            if (delay && !filter.holding && gaps) {
                if (!afterSkip) strip.save(output+"/unblocked-gap.png");
                ++afterSkip;
            }
            if (gaps) {
                ++misses;
                if (gaps>missing) {
                    missing=gaps;
                    if (!delay) strip.save(output+"/moving-gap.png");
                }
            }
        }
        filter.holding = false;
        settle();
        if (delay) {
            QEventLoop tick;
            QTimer::singleShot(80, &tick, &QEventLoop::quit);
            tick.exec();
            const auto preview = liveInkPixels(port,QRect(offset+QPoint(3,-8),QSize(length-9,17)));
            if (i==0) preview.save(output+"/recovered-while-held.png");
            if (missingInk(preview)) {
                if (!dropped) preview.save(output+"/skipped-while-held.png");
                ++dropped;
            }
        }
        send(QEvent::MouseButtonRelease,x,y);
        settle();
        if (stack->index()!=initial+1)
            throw std::runtime_error("split undo history");
        board->undo();
        settle();
    }
    qInfo()<<"MOVING RESULTS"<<misses<<"of"<<frames<<"frames missing ink,"<<count<<"moves";
    if (delay) {
        qInfo()<<"DELAYED INK"<<filter.skipped<<"skipped paint events,"<<dropped<<"interrupted strokes";
        qInfo()<<"RECOVERY"<<afterSkip<<"gaps across"<<frames-blockedSamples<<"unblocked moves";
        check(filter.skipped>0 && !dropped,"settled preview recovers from missed partial updates before release");
        check(!afterSkip, "first available move restores the entire visible stroke");
    } else {
        check(!missing,"mouse ink visible during irregular incremental moves");
    }
}

static void liveInkChecks(UBBoardController *board)
{
    auto *tools = UBDrawingController::drawingController();
    auto *view = board->controlView();
    auto *port = view->viewport();
    auto *window = port->window()->windowHandle();
    auto *stack = UBApplication::undoStack.data();
    port->window()->activateWindow();
    view->setFocus();
    tools->setPenColor(false, QColor(180,0,0),1);
    tools->setColorIndex(1);
    tools->setLineGeometryMode(UBDrawingController::StraightLineGeometry);
    tools->setLinePattern(UBDrawingController::SolidLinePattern);
    tools->setLineWidthValue(7);
    settle();
    int worstLive = 0, worstFinal = 0;
    int index = 0;
    const bool stress = qEnvironmentVariable("OPENBOARD_AUDIT_CASE") == "inkstress";
    for (qreal zoom : stress ? QList<qreal>{.35,.64,.87,1.0,1.23,1.7,2.1,3.1} : QList<qreal>{1.}) {
        view->setTransform(QTransform::fromScale(zoom,zoom));
        view->centerOn(2360,-1540);
        settle();
        for (int tool : {UBStylusTool::Pen, UBStylusTool::Line}) {
            if (stress && tool==UBStylusTool::Line) continue;
            tools->setStylusTool(tool);
            for (int step : {1,4,7,11,19}) {
                const auto initial = stack->index();
                const QPoint origin = port->rect().center()-QPoint(232,15);
                auto send = [&](QEvent::Type kind, int x) {
                    const QPoint pt = origin + QPoint(x,x<90 ? 0 : x<390 ? -1 : (x-390)/25-1);
                    const QPoint global = port->mapToGlobal(pt);
                    QMouseEvent event(kind, window->mapFromGlobal(global), global,
                            kind==QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                            kind==QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(window,&event);
                };
                send(QEvent::MouseButtonPress,0);
                for (int x=step; x<464; x+=step) {
                    send(QEvent::MouseMove,x);
                    if (!stress && (x/step)%7==0) settle();
                    if (stress && (x/step)%43==0) QCoreApplication::sendPostedEvents();
                }
                send(QEvent::MouseMove,464);
                const QRect rect(origin+QPoint(3,-10),QSize(458,21));
                auto frame = liveInkPixels(port,rect);
                int fast = missingInk(frame);
                settle();
                auto held = liveInkPixels(port,rect);
                int slow = missingInk(held);
                send(QEvent::MouseButtonRelease,464);
                settle();
                auto final = liveInkPixels(port,rect);
                int done = missingInk(final);
                qInfo()<<"INK sample"<<index<<"tool"<<tool<<"step"<<step<<"gaps immediate/held/released"<<fast<<slow<<done;
                const auto prefix = output + "/ink-" + QString::number(index++);
                frame.save(prefix+"-fast.png");
                held.save(prefix+"-held.png");
                final.save(prefix+"-final.png");
                worstLive = qMax(worstLive,qMax(fast,slow));
                worstFinal = qMax(worstFinal,done);
                check(stack->index()==initial+1,"single undo command for one continuous drag");
                board->undo();
                settle();
                check(missingInk(liveInkPixels(port,rect))==held.width(),"undo clears all live fragments");
            }
        }
    }
    check(!worstFinal,"solid finished strokes");
    check(!worstLive,"solid strokes while the button is still down");
}
