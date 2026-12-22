#include "T9Keyboard.h"

#include <QDateTimeEdit>
#include <QFontMetrics>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>

#include <algorithm>

using namespace AeaQt;

namespace {

// 键帽配色（模板常量；面板底色取 brandPanelColor()，与另两个键盘同款）
const QColor kKeyFace(255, 255, 255);
const QColor kKeyFunction(222, 238, 237);
const QColor kKeyPressed(190, 205, 204);
const QColor kKeyActive(20, 110, 106);
const QColor kKeyText(51, 51, 51);
const QColor kKeySubText(120, 120, 120);

const int kKeyboardWidth = 672;
const int kKeyboardHeight = 416;
const int kHeaderH = 64;
const int kGridTop = kHeaderH;   // 64：输入态切换不改变主键区位置
const int kMargin = 4;
const int kGap = 3;           // 键帽之间的留白（绘制内缩）
const int kKeyHitGap = 4;     // 相邻键命中区之间的死区（防相邻键误触）
const int kCloseSize = 64;    // 九宫格右上角收起键命中区；可见底板 58×58、图标 32×32
const int kDragThreshold = 16;        // 原 10px 在 5 寸上仅约 0.87mm，易误判拖动
const int kStripItemMin = 56;         // 横向条目最小宽（原 48）
const int kPunctItemHeight = 56;      // 左侧标点竖条单项高（原 44）

const int kMaxInputDigits = 32;  // 数字序列上限（与中文拼音缓冲同口径）
const int kMaxCandidates = 12;   // 候选栏最多词条（其余可滚动）
const int kMinLearnedLength = 3; // 短于该长度的直选序列不学习
const int kMaxLearnedWords = 200;  // 学过的词缓存上限（输入法缓存，非业务数据）

// 内置常用词：工业 HMI 常用英文 + 高频普通词。按空格分隔，启动时split。
// 业务词由宿主 setExtraWords 注入，用户输过的词进 QSettings，均优先于本表。
const QString kBuiltinWordText = QStringLiteral(
    "admin administrator user users password login logout root guest "
    "operator supervisor manager engineer technician auditor "
    "sample sampler sampling room rooms point points area zone location "
    "plan recipe batch lot filter flow pressure valve pump motor sensor "
    "chamber clean verify calibration calibrate status alarm error "
    "warning fault event record records data log logs audit report "
    "export import print save cancel delete edit add new open close "
    "start stop pause resume run setting settings config system device "
    "comm communication port serial uart protocol version firmware "
    "time date year month day hour minute second timer count total "
    "volume duration delay interval mode auto manual enable disable "
    "true false yes name code number type value unit level rate speed "
    "test testing check pass fail quality control standard method "
    "result results note notes comment reason signature approve review "
    "confirm apply reset default factory maintenance service support "
    "about info "
    "the and for are but not you all any can had her was one our out "
    "day get has him his how man now old see two way who boy did its "
    "let put say she too use bad big box car cat cow cup dog eat egg "
    "end far few fit fix fun gun hat hit hot job key kid law lay leg "
    "lie lot low map may mix near need next nice once only onto over "
    "page pay per pick play pull push rain read real rest ride ring "
    "rise road rock role roll rule safe said sail salt same sand sat "
    "save seat seem seen self sell send sent ship shoe shop show shut "
    "sick side sign sing sit site size skin sleep slow snow soft soil "
    "sold sole song soon sort sound south space speak speed spell "
    "spend spot stand star stay step stick still stone stood store "
    "storm story study stuff style suit summer sure sweet table take "
    "talk tall teach team tell ten term text than that them then they "
    "thin thing think third this those three threw throw tie tiny tip "
    "tire title today told tone tonight took tool top total touch "
    "toward town track trade train treat tree trip truck true try "
    "turn under unit until upon used usual very visit voice wait wake "
    "walk wall want warm wash watch water wave wear weather week "
    "weight west wheel where whether which while white whole whose "
    "why wide wife wild will win wind window wine wing winter wish "
    "with within without woman women wonder wood word work world "
    "would write wrong yard year yellow yet young your");

} // namespace

T9Key::T9Key(QWidget *parent)
    : QAbstractButton(parent)
{
    setFocusPolicy(Qt::NoFocus);
}

void T9Key::setLabels(const QString &main, const QString &sub)
{
    setText(main);
    m_sub = sub;
    update();
}

void T9Key::setRole(Role role)
{
    m_role = role;
    update();
}

void T9Key::setActive(bool on)
{
    if (m_active == on)
        return;
    m_active = on;
    update();
}

void T9Key::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF r = QRectF(rect()).adjusted(kGap, kGap, -kGap, -kGap);
    QColor face = m_role == Function ? kKeyFunction : kKeyFace;
    QColor ink = kKeyText;
    if (m_active) {
        face = kKeyActive;
        ink = Qt::white;
    }
    if (isDown())
        face = kKeyPressed;
    if (!isEnabled())
        ink = kKeySubText;

    QPainterPath path;
    path.addRoundedRect(r, 6, 6);
    p.fillPath(path, face);

    // 无文字 + 有图标：居中画图标（现画 QIcon，不依赖图片解码插件）
    if (text().isEmpty() && !icon().isNull()) {
        const int side = qRound(qMin(r.width(), r.height()) * 0.55);
        const QRect iconRect(qRound(r.center().x()) - side / 2,
                             qRound(r.center().y()) - side / 2,
                             side, side);
        icon().paint(&p, iconRect, Qt::AlignCenter,
                     isEnabled() ? QIcon::Normal : QIcon::Disabled,
                     isDown() ? QIcon::On : QIcon::Off);
        return;
    }

    QFont mainFont = font();
    // 初始档：1-2 字 28px，>2 字 18px；再按实际字宽逐级缩字。
    // 7 寸英文 Backspace@18px 约 89px > 键帽可用宽 74px，只按字符数一刀切会裁字；
    // 这里用 horizontalAdvance 实测兜底（下限 12px），Symbols/Backspace 都完整显示。
    int mainPx = text().size() > 2 ? 18 : 28;
    const int availTextWidth = qMax(1, int(r.width()) - 4);
    for (; mainPx > 12; --mainPx) {
        QFont probe = mainFont;
        probe.setPixelSize(mainPx);
        if (QFontMetrics(probe).horizontalAdvance(text()) <= availTextWidth)
            break;
    }
    mainFont.setPixelSize(mainPx);
    p.setFont(mainFont);
    p.setPen(ink);
    if (m_sub.isEmpty()) {
        p.drawText(r, Qt::AlignCenter, text());
        return;
    }

    // 主字偏上、副字在下（数字 + 字母组）
    const QRectF top(r.left(), r.top() + 4, r.width(), r.height() * 0.55);
    const QRectF bottom(r.left(), r.top() + r.height() * 0.55, r.width(), r.height() * 0.40);
    p.drawText(top, Qt::AlignHCenter | Qt::AlignBottom, text());
    QFont subFont = font();
    subFont.setPixelSize(16);
    p.setFont(subFont);
    p.setPen(m_active ? QColor(Qt::white) : kKeySubText);
    p.drawText(bottom, Qt::AlignHCenter | Qt::AlignTop, m_sub);
}

T9Strip::T9Strip(Qt::Orientation orientation, QWidget *parent)
    : QWidget(parent)
    , m_orientation(orientation)
    , m_background(Qt::transparent)
    , m_text(kKeyText)
    , m_accent(kKeyActive)
{
    setFocusPolicy(Qt::NoFocus);
}

void T9Strip::setItems(const QStringList &items)
{
    m_items = items;
    m_highlight = -1;
    m_scroll = 0;
    relayoutItems();
    update();
}

void T9Strip::setPlaceholder(const QString &text)
{
    m_placeholder = text;
    update();
}

void T9Strip::setEchoText(const QString &text)
{
    if (m_echoText == text)
        return;
    m_echoText = text;
    relayoutItems();
    update();
}

void T9Strip::setHighlight(int index)
{
    m_highlight = index;
    update();
}

void T9Strip::setFontPixelSize(int px)
{
    m_fontPx = px;
    relayoutItems();
    update();
}

void T9Strip::setColors(const QColor &background, const QColor &text, const QColor &accent)
{
    m_background = background;
    m_text = text;
    m_accent = accent;
    update();
}

void T9Strip::resizeEvent(QResizeEvent *)
{
    relayoutItems();
}

int T9Strip::axis(const QPoint &p) const
{
    return m_orientation == Qt::Horizontal ? p.x() : p.y();
}

int T9Strip::viewLength() const
{
    return m_orientation == Qt::Horizontal ? width() : height();
}

int T9Strip::maxScroll() const
{
    if (m_starts.isEmpty())
        return 0;
    const int content = m_starts.last() + m_lengths.last() - m_echoWidth;
    return qMax(0, content - (viewLength() - m_echoWidth));
}

void T9Strip::relayoutItems()
{
    m_starts.clear();
    m_lengths.clear();
    QFont f = font();
    f.setPixelSize(m_fontPx);
    const QFontMetrics fm(f);
    int pos = 0;
    if (m_orientation == Qt::Horizontal && !m_echoText.isEmpty()) {
        const int echoNeedW = fm.horizontalAdvance(m_echoText) + 24;
        const int echoLimit = m_items.isEmpty() ? viewLength() : qMax(1, viewLength() * 3 / 5);
        pos = qBound(0, echoNeedW, echoLimit);
    }
    m_echoWidth = pos;
    for (const QString &item : m_items) {
        // 横向按文字宽 + 左右留白（单字也不小于 kStripItemMin=56，保证可点）；纵向固定行高
        const int len = m_orientation == Qt::Horizontal
                ? qMax(kStripItemMin, fm.horizontalAdvance(item) + 28)
                : kPunctItemHeight;
        m_starts.append(pos);
        m_lengths.append(len);
        pos += len;
    }
    m_scroll = qBound(0, m_scroll, maxScroll());
}

int T9Strip::itemAt(const QPoint &p) const
{
    const int pressedAxis = axis(p);
    if (m_orientation == Qt::Horizontal && pressedAxis < m_echoWidth)
        return -1;
    const int a = pressedAxis - m_echoWidth + m_scroll;
    for (int i = 0; i < m_starts.size(); ++i) {
        if (a >= m_starts.at(i) && a < m_starts.at(i) + m_lengths.at(i))
            return i;
    }
    return -1;
}

void T9Strip::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_background.alpha() > 0) {
        QPainterPath bg;
        bg.addRoundedRect(QRectF(rect()).adjusted(kGap, kGap, -kGap, -kGap), 6, 6);
        p.fillPath(bg, m_background);
    }

    QFont f = font();
    f.setPixelSize(m_fontPx);
    p.setFont(f);

    if (m_echoWidth > 0) {
        p.setPen(m_text);
        const QRect echoRect(12, 0, qMax(1, m_echoWidth - 24), height());
        p.drawText(echoRect, Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(f).elidedText(m_echoText, Qt::ElideLeft, echoRect.width()));
    }

    if (m_items.isEmpty()) {
        if (m_echoText.isEmpty() && !m_placeholder.isEmpty()) {
            QColor c = m_text;
            c.setAlpha(140);
            p.setPen(c);
            p.drawText(rect().adjusted(12, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       m_placeholder);
        }
        return;
    }

    if (m_echoWidth > 0)
        p.setClipRect(QRect(m_echoWidth, 0, qMax(0, viewLength() - m_echoWidth), height()));

    for (int i = 0; i < m_items.size(); ++i) {
        const int start = m_starts.at(i) - m_scroll;
        const int len = m_lengths.at(i);
        if (start + len < 0 || start > viewLength())
            continue;
        const QRect cell = m_orientation == Qt::Horizontal
                ? QRect(start, 0, len, height())
                : QRect(0, start, width(), len);
        if (i == m_highlight) {
            QPainterPath hl;
            hl.addRoundedRect(QRectF(cell).adjusted(4, 6, -4, -6), 6, 6);
            p.fillPath(hl, m_accent);
            p.setPen(Qt::white);
        } else if (m_pressed && !m_dragging && i == m_pressIndex) {
            QPainterPath pr;
            const QRectF prRect = m_orientation == Qt::Horizontal
                    ? QRectF(cell).adjusted(4, 6, -4, -6)
                    : QRectF(cell).adjusted(kGap + 2, 3, -(kGap + 2), -3);
            pr.addRoundedRect(prRect, 6, 6);
            p.fillPath(pr, kKeyPressed);
            p.setPen(m_text);
        } else {
            p.setPen(m_text);
        }
        p.drawText(cell, Qt::AlignCenter, m_items.at(i));
    }
}

void T9Strip::mousePressEvent(QMouseEvent *event)
{
    m_pressed = true;
    m_dragging = false;
    m_pressAxis = axis(event->pos());
    m_pressScroll = m_scroll;
    // 记住按下时的条目：抬起时若手指小范围滑动（< kDragThreshold）越到邻格，
    // 只按原按下条目判定，避免选中/上屏相邻候选或标点。
    m_pressIndex = itemAt(event->pos());
    if (m_pressIndex >= 0)
        update();
}

void T9Strip::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_pressed)
        return;
    const int delta = axis(event->pos()) - m_pressAxis;
    if (!m_dragging && qAbs(delta) < kDragThreshold)
        return;
    m_dragging = true;
    m_scroll = qBound(0, m_pressScroll - delta, maxScroll());
    update();
}

void T9Strip::mouseReleaseEvent(QMouseEvent *event)
{
    const bool click = m_pressed && !m_dragging;
    const int pressedIndex = m_pressIndex;
    const bool needUpdate = m_pressIndex >= 0 && !m_dragging;
    m_pressed = false;
    m_dragging = false;
    m_pressIndex = -1;
    if (needUpdate)
        update();
    if (!click)
        return;
    const int index = itemAt(event->pos());
    if (index >= 0 && index == pressedIndex)
        emit itemClicked(index);
}

T9Keyboard::T9Keyboard(QWidget *parent)
    : AbstractKeyboard(parent)
{
    setFixedSize(kKeyboardWidth, kKeyboardHeight);

    loadLearned();   // 学过的词（QSettings）并入词表，优先于内置表

    // K3：词库后台加载；加载完成前候选栏显示"词库加载中…"，组合栏照常可用
    m_engine = new T9PinyinEngine(this);
    connect(m_engine, &T9PinyinEngine::ready, this, [this] {
        if (!m_input.isEmpty())
            refreshChinese();
    });
    m_engine->loadAsync();

    m_compBar = new T9Strip(Qt::Horizontal, this);
    m_compBar->setFontPixelSize(22);
    m_compBar->setColors(Qt::transparent, Qt::white, kKeyActive);
    connect(m_compBar, &T9Strip::itemClicked, this, &T9Keyboard::onCompositionClicked);

    m_candBar = new T9Strip(Qt::Horizontal, this);
    m_candBar->setFontPixelSize(26);
    m_candBar->setColors(kKeyFace, kKeyText, kKeyActive);
    connect(m_candBar, &T9Strip::itemClicked, this, &T9Keyboard::onCandidateClicked);

    m_punctStrip = new T9Strip(Qt::Vertical, this);
    m_punctStrip->setFontPixelSize(24);
    m_punctStrip->setColors(kKeyFunction, kKeyText, kKeyActive);
    connect(m_punctStrip, &T9Strip::itemClicked, this, &T9Keyboard::onPunctClicked);

    for (int id = 0; id < KeyCount; ++id)
        m_keys.append(addKey(id));
    m_keys.at(KeyBack)->setAutoRepeat(true);
    m_keys.at(KeyBack)->setAutoRepeatDelay(500);
    m_keys.at(KeyBack)->setAutoRepeatInterval(80);
    m_keys.at(KeyHide)->setLabels(QString());
    m_keys.at(KeyHide)->setIcon(keyIcon(KeyIcon::Hide, kKeyText));

    for (int i = 0; i < 24; ++i) {
        T9Key *key = new T9Key(this);
        connect(key, &QAbstractButton::clicked, this, [this, i] { onSymbolClicked(i); });
        m_symbolKeys.append(key);
    }

    // 键盘随输入框切换常驻可见（不经 hide），换框时学掉上一个框输成词、清掉缓冲
    connect(qApp, &QApplication::focusChanged, this, [this] {
        learnPendingWord();
        resetComposition();
        updateEcho();
        // 宿主场景词：输入框可挂 "t9Words" 动态属性（QStringList），聚焦即生效；
        // 没挂该属性的字段保持当前词集不动（如登录页喂的账户 ID）
        if (QWidget *w = QApplication::focusWidget()) {
            const QVariant v = w->property("t9Words");
            if (v.isValid())
                setExtraWords(v.toStringList());
        }
    });

    layoutKeys();
    applyMode();
}

T9Keyboard::~T9Keyboard() = default;

T9Key *T9Keyboard::addKey(int id)
{
    T9Key *key = new T9Key(this);
    const bool function = id == KeySymbol || id == KeyNum || id == KeyLang
            || id == KeyBack || id == KeyClear || id == KeyEnter || id == KeyLayout
            || id == KeyHide;
    key->setRole(function ? T9Key::Function : T9Key::Normal);
    connect(key, &QAbstractButton::clicked, this, [this, id] { onKey(id); });
    return key;
}

void T9Keyboard::layoutKeys()
{
    /*
     * 小屏自适应键位（2026-12-15）：
     * - 宽度由宿主按屏下发（5in 704 / 7in 584；不接宿主时默认 672）；边列/中列按
     *   width() 推导，右列右缘锚定 width()−kMargin，任意宽度都不出界；
     * - 高度不再写死：4 行等分 (height() − kGridTop)，
     *   5in 宿主设 504（rowH=110）、7in 设 448（rowH=96）；默认 416 得回 88；
     * - 相邻键几何之间留 kKeyHitGap=4，绘制再各内缩 kGap=3 → 视觉缝约 10px，
     *   手指落在缝里不触发相邻键，也不收起键盘；
     * - 默认 672x416 时 rowH=88、keyH=84、side=92、midWidth=154。
     */
    const int rowH = qMax(1, (height() - kGridTop) / 4);
    const int keyH = qMax(1, rowH - kKeyHitGap);
    const int side = qMax(56, qRound((width() - 2 * kMargin) * 92.0 / 664.0));
    const int left = kMargin;
    const int rightX = width() - kMargin - side;
    const int midX = left + side + kKeyHitGap;
    const int midWidth = qMax(1, (rightX - midX - 3 * kKeyHitGap) / 3);
    auto rowY = [rowH](int row) { return kGridTop + row * rowH; };

    layoutHeader();

    m_keys.at(KeySymbol)->setGeometry(left, rowY(0), side, keyH);
    m_punctStrip->setGeometry(left + kGap, rowY(1) + kGap,
                              side - 2 * kGap, 2 * rowH - 2 * kGap);
    m_keys.at(KeyNum)->setGeometry(left, rowY(3), side, keyH);

    for (int n = 1; n <= 9; ++n) {
        const int row = (n - 1) / 3;
        const int col = (n - 1) % 3;
        m_keys.at(KeyD1 + n - 1)->setGeometry(
                    midX + col * (midWidth + kKeyHitGap),
                    rowY(row), midWidth, keyH);
    }
    // 末行三键各占一列：中/英 | 0 空格 | 全键盘（布局切换，回 26 键）。
    // aerocount 分叉线删掉大小写键后是两键各 1.5 列；合回模板并存时第三列给布局切换
    m_keys.at(KeyLang)->setGeometry(midX, rowY(3), midWidth, keyH);
    m_keys.at(KeyD0)->setGeometry(midX + (midWidth + kKeyHitGap), rowY(3),
                                  midWidth, keyH);
    m_keys.at(KeyLayout)->setGeometry(midX + 2 * (midWidth + kKeyHitGap), rowY(3),
                                      midWidth, keyH);

    m_keys.at(KeyBack)->setGeometry(rightX, rowY(0), side, keyH);
    m_keys.at(KeyClear)->setGeometry(rightX, rowY(1), side, keyH);
    m_keys.at(KeyEnter)->setGeometry(rightX, rowY(2), side, 2 * rowH - kKeyHitGap);

    // 符号页：8 列 x 3 行，占 left..rightX（避开右列退格/清空/确认），
    // 8 列之间与末列到右列各留 kKeyHitGap 死区；m_symbolKeys 建在 m_keys 之后、
    // Z 序在上，若按全宽铺会盖住右列按键（对抗审查抓到的回归）。
    const int symbolWidth = qMax(1, (rightX - left - 8 * kKeyHitGap) / 8);
    for (int i = 0; i < m_symbolKeys.size(); ++i) {
        m_symbolKeys.at(i)->setGeometry(
                    left + (i % 8) * (symbolWidth + kKeyHitGap),
                    rowY(i / 8), symbolWidth, keyH);
    }
}

void T9Keyboard::layoutHeader()
{
    // 左侧总宽 = 屏幕宽 − 左边距 − 收回键 − 栏间距 − 收回键右边距。
    // 7in 584 → 508；5in 704 → 628。
    const int availW = qMax(1, width() - kMargin - kCloseSize - kKeyHitGap - kMargin);
    m_keys.at(KeyHide)->setGeometry(width() - kMargin - kCloseSize, 0,
                                    kCloseSize, kHeaderH);

    const bool composing = !m_echoActive
            && ((m_mode == Chinese && !m_input.isEmpty())
                || (m_mode == English && !m_engInput.isEmpty()));
    if (!composing) {
        // 数字/符号/空闲态：隐藏组合栏，候选栏独占整行，避免空首行。
        m_compBar->setGeometry(kMargin, 0, availW, kHeaderH);
        m_compBar->hide();
        m_candBar->setGeometry(kMargin, 0, availW, kHeaderH);
        m_candBar->show();
        return;
    }

    // 组合栏按内容需求分配，限制在 120..180px；候选栏吃掉剩余宽度。
    QFont compFont = m_compBar->font();
    compFont.setPixelSize(22);
    const QFontMetrics compMetrics(compFont);
    int compNeedW = 0;
    for (const QString &item : m_compBar->items())
        compNeedW += qMax(kStripItemMin, compMetrics.horizontalAdvance(item) + 28);
    const int compWidth = qBound(120, compNeedW, 180);

    m_compBar->setGeometry(kMargin, 0, compWidth, kHeaderH);
    m_compBar->show();
    m_candBar->setGeometry(kMargin + compWidth + kKeyHitGap, 0,
                           availW - compWidth - kKeyHitGap, kHeaderH);
    m_candBar->show();
}

void T9Keyboard::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    path.addRoundedRect(QRectF(rect()), kCornerRadius, kCornerRadius);
    p.fillPath(path, brandPanelColor());
}

void T9Keyboard::resizeEvent(QResizeEvent *e)
{
    AbstractKeyboard::resizeEvent(e);
    // 外部钳宽/放大后必须重排：键帽是绝对坐标，构造期 layoutKeys() 只跑一次，
    // 不随 resize 更新就会右列出界（2026-11-20 板上实测「数字的右侧没有显示出来」）。
    layoutKeys();
    const QRegion m = roundedWindowMask(size(), kCornerRadius);
    if (mask() != m)
        setMask(m);
}

void T9Keyboard::hideEvent(QHideEvent *event)
{
    learnPendingWord();
    resetComposition();
    AbstractKeyboard::hideEvent(event);
}

QStringList T9Keyboard::punctuation() const
{
    // 数字页同样把 @ 放首位（2026-10-26 现场反馈：数字界面找不到 @，
    // 输带 @ 的密码要来回切页）
    if (m_mode == Digits)
        return {QStringLiteral("@"), QStringLiteral("+"), QStringLiteral("-"), QStringLiteral("*"),
                QStringLiteral("/"), QStringLiteral("%"), QStringLiteral("="),
                QStringLiteral(":"), QStringLiteral("("), QStringLiteral(")")};
    // @ 提到首位（2026-10-26 现场反馈「@ 藏得太深」）：左侧竖条只露约 2.8 项，
    // 原先 @ 排第 8 要滚到底才看得到；账户/邮箱/密码里 @ 是最常用的英文符号
    if (m_mode == English)
        return {QStringLiteral("@"), QStringLiteral(","), QStringLiteral("."),
                QStringLiteral("?"), QStringLiteral("!"), QStringLiteral(":"),
                QStringLiteral(";"), QStringLiteral("'")};
    return {QStringLiteral("，"), QStringLiteral("。"), QStringLiteral("？"),
            QStringLiteral("！"), QStringLiteral("、"), QStringLiteral("："),
            QStringLiteral("；"), QStringLiteral("…")};
}

QStringList T9Keyboard::symbolPage() const
{
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
    if (m_symbolPage == 0) {
        return QString::fromUtf8("，。？！、：；…“”‘’（）《》—·￥【】～「」")
                .split(QString(), Qt::SkipEmptyParts);
    }
    // @ 放英文符号页首位（同上，2026-10-26）
    return QString::fromLatin1("@,.?!:;'\"()[]{}<>#$%&*_~")
            .split(QString(), Qt::SkipEmptyParts);
#else
    if (m_symbolPage == 0) {
        return QString::fromUtf8("，。？！、：；…“”‘’（）《》—·￥【】～「」")
                .split(QString(), QString::SkipEmptyParts);
    }
    // @ 放英文符号页首位（同上，2026-10-26）
    return QString::fromLatin1("@,.?!:;'\"()[]{}<>#$%&*_~")
            .split(QString(), QString::SkipEmptyParts);
#endif
}

void T9Keyboard::setMode(Mode mode)
{
    learnPendingWord();
    resetComposition();
    if (mode == Chinese || mode == English)
        m_textMode = mode;
    m_mode = mode;
    applyMode();
}

void T9Keyboard::restoreTextMode()
{
    if (m_mode == Chinese || m_mode == English)
        return;
    setMode(m_englishOnly ? English : m_textMode);
}

void T9Keyboard::applyMode()
{
    static const char *const groups[10] = {
        "", "", "abc", "def", "ghi", "jkl", "mno", "pqrs", "tuv", "wxyz"
    };
    const bool text = m_mode == Chinese || m_mode == English;
    const bool symbols = m_mode == Symbols;

    for (int n = 1; n <= 9; ++n) {
        T9Key *key = m_keys.at(KeyD1 + n - 1);
        key->setVisible(!symbols);
        QString sub;
        if (m_mode == Chinese)
            sub = n == 1 ? tr("分词") : QString::fromLatin1(groups[n]).toUpper();
        else if (m_mode == English)
            sub = n == 1 ? QStringLiteral("@.,?!") : QString::fromLatin1(groups[n]);
        key->setLabels(QString::number(n), sub);
    }

    m_keys.at(KeySymbol)->setVisible(!symbols);
    m_keys.at(KeySymbol)->setLabels(tr("符号"));
    m_punctStrip->setVisible(!symbols);
    m_punctStrip->setItems(punctuation());
    // 数字/符号页里该键是"回文本模式"：键帽直接写回到哪（拼音/英文），
    // 不写笼统的「返回」——操作员一眼知道按下去是什么输入法（2026-10-26 现场反馈）
    m_keys.at(KeyNum)->setLabels(text ? QStringLiteral("123")
                                      : (m_textMode == Chinese ? tr("拼音") : tr("英文")));

    T9Key *lang = m_keys.at(KeyLang);
    T9Key *zero = m_keys.at(KeyD0);
    if (m_mode == Digits) {
        lang->setLabels(QStringLiteral("."));
        zero->setLabels(QStringLiteral("0"));
    } else if (symbols) {
        lang->setLabels(m_symbolPage == 0 ? tr("英文符号") : tr("中文符号"));
        zero->setLabels(tr("空格"));
    } else {
        lang->setLabels(m_mode == Chinese ? tr("中") : QStringLiteral("En"), tr("中/英"));
        zero->setLabels(QStringLiteral("0"), tr("空格"));
    }

    const QStringList page = symbolPage();
    for (int i = 0; i < m_symbolKeys.size(); ++i) {
        T9Key *key = m_symbolKeys.at(i);
        key->setVisible(symbols && i < page.size());
        if (i < page.size())
            key->setLabels(page.at(i));
    }

    // 中/英键只在文本模式下受英文-only 约束（数字页它是「.」、符号页是翻页，照常可用）
    lang->setEnabled(!(m_englishOnly && text));
    m_keys.at(KeyLayout)->setLabels(tr("全键盘"));
    m_keys.at(KeyLayout)->setVisible(!symbols);

    m_keys.at(KeyBack)->setLabels(tr("退格"));
    m_keys.at(KeyClear)->setLabels(tr("清空"));
    m_keys.at(KeyEnter)->setLabels(tr("确认"));

    if (m_mode == Chinese) {
        refreshChinese();
    } else if (m_mode == English) {
        refreshEnglish();
    } else {
        m_compBar->setItems({});
        m_candBar->setItems({});
        m_candBar->setPlaceholder(QString());
    }
    layoutHeader();
}

namespace {

// 英文数字键的字符序列（候选栏字母直选与中文模式副标签共用）
QString tapLetters(int digit)
{
    static const char *const table[10] = {
        "", "@.,?!1", "abc2", "def3", "ghi4", "jkl5", "mno6", "pqrs7", "tuv8", "wxyz9"
    };
    return digit >= 1 && digit <= 9 ? QString::fromLatin1(table[digit]) : QString();
}

} // namespace

void T9Keyboard::commitText(const QString &text)
{
    // 记录上屏目标是不是密码框：learnPendingWord 在焦点切换时也会调，那时焦点
    // 已是新字段，不能当场判断，只能在提交这一刻记下
    const QLineEdit *target = qobject_cast<const QLineEdit *>(QApplication::focusWidget());
    m_lastTargetPassword = target && target->echoMode() == QLineEdit::Password;
    int keyCode = int(Qt::Key_unknown);
    if (text == QLatin1String(" ")) {
        keyCode = int(Qt::Key_Space);
    } else if (text.size() == 1) {
        const ushort uc = text.at(0).unicode();
        if (uc >= '0' && uc <= '9')
            keyCode = int(Qt::Key_0) + (uc - '0');
        else if (uc == '.')
            keyCode = int(Qt::Key_Period);
    }
    onKeyPressed(keyCode, text);
    updateEcho();
}

void T9Keyboard::commitEnglishItem(const QString &item, bool isWord)
{
    if (isWord)
        m_typedWord.clear();   // 整词上屏，字母缓冲作废（词已在词表里）
    else
        m_typedWord.append(item);
    commitText(item);
    m_engInput.clear();
    refreshEnglish();
}

void T9Keyboard::sendBackspace()
{
    // 退到输入框内容了：直选字母缓冲作废，避免把删改中的片段学成错词
    m_typedWord.clear();
    onKeyPressed(Qt::Key_Backspace, QString());
    updateEcho();
}

void T9Keyboard::onKey(int id)
{
    switch (id) {
    case KeyEnter: {
        // 确认 = 主动失焦 + 收起（与旧全键盘同一路径；失焦时 QLineEdit 自发一次
        // editingFinished，不要再手动 emit，否则双发——T11）
        learnPendingWord();
        resetComposition();
        if (QWidget *w = QApplication::focusWidget())
            w->clearFocus();
        hide();
        return;
    }
    case KeyHide:
        // 只收起键盘，不主动 clearFocus：不触发 editingFinished，输入框保持焦点；
        // 再次点同一输入框时 InputManager::eventFilter 的输入框分支会重新 show。
        hide();
        return;
    case KeyClear: {
        resetComposition();
        QWidget *w = QApplication::focusWidget();
        auto *spin = qobject_cast<QAbstractSpinBox *>(w);
        if (!spin && qobject_cast<QLineEdit *>(w))
            spin = qobject_cast<QAbstractSpinBox *>(w->parentWidget());
        if (qobject_cast<QDateTimeEdit *>(spin)) {
            onKeyPressed(Qt::Key_Clear, QString());
        } else if (spin) {
            spin->selectAll();
        } else if (auto *edit = qobject_cast<QLineEdit *>(w)) {
            edit->clear();
        } else if (w && w->inherits("QTextEdit")) {
            QMetaObject::invokeMethod(w, "clear");
        }
        updateEcho();
        return;
    }
    case KeyBack:
        // 退格：中文缓冲 / 英文数字序列非空先删缓冲；否则删输入框里的字
        if (m_mode == Chinese && !m_input.isEmpty()) {
            m_input.chop(1);
            m_locked.clear();
            refreshChinese();
            return;
        }
        if (m_mode == English && !m_engInput.isEmpty()) {
            m_engInput.chop(1);
            refreshEnglish();
            return;
        }
        sendBackspace();
        return;
    case KeySymbol:
        m_symbolPage = m_textMode == English ? 1 : 0;
        setMode(Symbols);
        return;
    case KeyNum:
        setMode(m_mode == Chinese || m_mode == English ? Digits : m_textMode);
        return;
    case KeyLang:
        if (m_mode == Digits) {
            commitText(QStringLiteral("."));
        } else if (m_mode == Symbols) {
            m_symbolPage ^= 1;
            applyMode();
        } else if (!m_englishOnly) {
            setMode(m_mode == Chinese ? English : Chinese);
        }
        return;
    case KeyLayout:
        // 只发请求：InputManager 收起九宫格、弹 26 键（排队执行，不在按键回调里自隐藏）
        learnPendingWord();
        resetComposition();
        emit layoutSwitchRequested();
        return;
    case KeyD0:
        if (m_mode == Digits) {
            commitText(QStringLiteral("0"));
        } else if (m_mode == Chinese) {
            // 有拼音时 0 上屏首选（手机九宫格习惯），无拼音时是空格
            if (!commitFirstCandidate())
                commitText(QStringLiteral(" "));
        } else {
            learnPendingWord();
            resetComposition();
            commitText(QStringLiteral(" "));
        }
        return;
    default:
        break;
    }

    const int digit = id - KeyD1 + 1;
    if (digit < 1 || digit > 9)
        return;
    if (m_mode == Digits)
        commitText(QString::number(digit));
    else if (m_mode == Chinese)
        onDigit(digit);
    else if (m_mode == English)
        onEnglishDigit(digit);
}

void T9Keyboard::onEnglishDigit(int digit)
{
    if (m_engInput.size() >= kMaxInputDigits)
        return;
    m_engInput.append(char('0' + digit));
    refreshEnglish();
}

void T9Keyboard::refreshEnglish()
{
    if (m_mode != English)
        return;
    // 候选栏：数字序列匹配的词（学习 → 业务 → 内置，见 matchWords）。
    // 密码框不联想单词（2026-10-26 aerocount 板上反馈）：①字母组原先排在 12 个词之后，
    // 候选栏一屏只看得见 admin/administrator… 这类词，按 2 看不到「a b c 2 A B C」；
    // ②密码框给出常见词联想等于提示弱口令。密码框候选栏只放末位键的字母直选
    const QStringList words = m_echoActive ? QStringList() : matchWords(m_engInput);
    m_engWordCount = words.size();

    // 顶部组合栏：末位数字键的字母直选——小写在前、大写在后（a b c A B C），
    // 点选即上屏，没有多击的时间限制。密码场景该区域让给回显，字母并入候选栏。
    QStringList letters;
    if (!m_engInput.isEmpty()) {
        // 顺序 a b c A B C 2：小写一组、大写一组、最后数字/标点（原实现交错成
        // a A b B c C，与本注释及现场期望「abcABC」不符，2026-10-26 改正）
        const QString group = tapLetters(m_engInput.right(1).toInt());
        QStringList upper;
        QStringList others;
        for (const QChar c : group) {
            if (c.isLetter()) {
                letters.append(c);
                upper.append(c.toUpper());
            } else {
                others.append(c);
            }
        }
        letters << upper << others;
    }

    if (m_echoActive) {
        m_compBar->setItems({});
        m_candBar->setItems(words + letters);
    } else {
        m_compBar->setItems(letters);
        m_candBar->setItems(words);
    }
    m_compBar->setHighlight(-1);
    m_candBar->setHighlight(-1);
    m_candBar->setPlaceholder(QString());
    layoutHeader();
    update();   // 回显文字由候选栏自绘，随条目一起刷新
}

void T9Keyboard::setEnglishOnly(bool enabled)
{
    if (m_englishOnly == enabled)
        return;
    m_englishOnly = enabled;
    if (enabled && m_textMode == Chinese) {
        // 先退出中文再上锁；在数字/符号页时只改返回目标，不打断当前页
        if (m_mode == Chinese) {
            setMode(English);
            return;   // setMode 内已 applyMode
        }
        m_textMode = English;
    }
    applyMode();
}

bool T9Keyboard::isChineseMode() const
{
    return m_textMode == Chinese;
}

void T9Keyboard::setChineseMode(bool chinese)
{
    if (chinese && m_englishOnly)
        return;
    const Mode target = chinese ? Chinese : English;
    if (m_mode == Chinese || m_mode == English) {
        if (m_mode != target)
            setMode(target);
    } else {
        m_textMode = target;   // 数字/符号页：返回时落到目标文本模式
    }
}

void T9Keyboard::setExtraWords(const QStringList &words)
{
    m_extra = words;
    rebuildWords();
    if (m_mode == English)
        refreshEnglish();
}

void T9Keyboard::updateEcho()
{
    // 安全/隐私口径（2026-12-21）：密码框输入时不在键盘上回显任何已输内容，
    // 仅靠 m_lastTargetPassword 保护不把密码学进词表。
    if (!m_echoActive && m_echoText.isEmpty())
        return;
    m_echoActive = false;
    m_echoText.clear();
    m_candBar->setEchoText(QString());
    if (m_mode == English) {
        refreshEnglish();
    } else {
        layoutHeader();
        update();
    }
}

QByteArray T9Keyboard::encodeWord(const QString &word) const
{
    QByteArray out;
    out.reserve(word.size());
    for (const QChar c : word.toLower()) {
        if (c >= QLatin1Char('a') && c <= QLatin1Char('c'))
            out.append('2');
        else if (c >= QLatin1Char('d') && c <= QLatin1Char('f'))
            out.append('3');
        else if (c >= QLatin1Char('g') && c <= QLatin1Char('i'))
            out.append('4');
        else if (c >= QLatin1Char('j') && c <= QLatin1Char('l'))
            out.append('5');
        else if (c >= QLatin1Char('m') && c <= QLatin1Char('o'))
            out.append('6');
        else if (c >= QLatin1Char('p') && c <= QLatin1Char('s'))
            out.append('7');
        else if (c >= QLatin1Char('t') && c <= QLatin1Char('v'))
            out.append('8');
        else if (c >= QLatin1Char('w') && c <= QLatin1Char('z'))
            out.append('9');
        else if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
            out.append(c.toLatin1());   // 代码里的数字原样进编码（Sch01 → 72401，
                                        // 否则按满串永远匹配不上带数字的代码）
        // 其余非字母数字（空格/连字符/中文）不进编码
    }
    return out;
}

void T9Keyboard::rebuildWords()
{
    m_words.clear();
    QStringList seen;   // 小写去重：学习 → 业务 → 内置，先到先得
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
    const QStringList builtin =
            kBuiltinWordText.split(QLatin1Char(' '), Qt::SkipEmptyParts);
#else
    const QStringList builtin =
            kBuiltinWordText.split(QLatin1Char(' '), QString::SkipEmptyParts);
#endif
    const auto appendUnique = [&](const QString &word) {
        const QString key = word.toLower();
        if (word.isEmpty() || seen.contains(key))
            return;
        seen.append(key);
        m_words.append(qMakePair(word, encodeWord(word)));
    };
    for (const QString &w : m_learned)
        appendUnique(w);
    for (const QString &w : m_extra)
        appendUnique(w);
    for (const QString &w : builtin)
        appendUnique(w);
}

QStringList T9Keyboard::matchWords(const QByteArray &seq) const
{
    if (seq.isEmpty())
        return {};
    QStringList exact;
    QStringList prefix;
    for (const auto &w : m_words) {
        if (w.second == seq)
            exact.append(w.first);
        else if (w.second.startsWith(seq))
            prefix.append(w.first);
    }
    // 前缀匹配短词优先（更接近输入目标），组内保持来源优先级
    std::stable_sort(prefix.begin(), prefix.end(), [](const QString &a, const QString &b) {
        return a.size() < b.size();
    });
    QStringList result = exact + prefix;
    while (result.size() > kMaxCandidates)
        result.removeLast();
    return result;
}

void T9Keyboard::learnWord(const QString &word)
{
    if (word.size() < kMinLearnedLength)
        return;
    const QString key = word.toLower();
    for (const auto &w : m_words) {
        if (w.first.toLower() == key)
            return;   // 词表里已有（内置/业务/学过的），不重复记
    }
    m_learned.prepend(word);
    // 学过的词是输入法缓存不是业务数据，设上限防无限增长（超出丢最旧）
    while (m_learned.size() > kMaxLearnedWords)
        m_learned.removeLast();
    rebuildWords();
    saveLearned();
}

void T9Keyboard::learnPendingWord()
{
    if (m_typedWord.size() < kMinLearnedLength) {
        m_typedWord.clear();
        return;
    }
    // 密码框输入的内容不进词表：明文落配置有暴露风险，密码也不该进候选
    if (!m_lastTargetPassword)
        learnWord(m_typedWord);
    m_typedWord.clear();
}

void T9Keyboard::loadLearned()
{
    const QSettings settings;
    m_learned = settings.value(QStringLiteral("T9Keyboard/learnedWords")).toStringList();
    rebuildWords();
}

void T9Keyboard::saveLearned() const
{
    QSettings settings;
    settings.setValue(QStringLiteral("T9Keyboard/learnedWords"), m_learned);
}

void T9Keyboard::onDigit(int digit)
{
    if (digit == 1) {
        // 1 = 分词符：只在两段数字之间有意义
        if (m_input.isEmpty() || m_input.endsWith('\''))
            return;
        m_input.append('\'');
    } else {
        if (T9PinyinEngine::stripSeparators(m_input).size() >= 32)
            return;
        m_input.append(char('0' + digit));
    }
    m_locked.clear();
    refreshChinese();
}

void T9Keyboard::resetComposition()
{
    m_input.clear();
    m_engInput.clear();
    m_typedWord.clear();
    m_locked.clear();
    m_comps.clear();
    m_cands.clear();
    if (m_mode == Chinese) {
        m_compBar->setItems({});
        m_candBar->setItems({});
        m_candBar->setPlaceholder(QString());
    } else if (m_mode == English) {
        refreshEnglish();
    }
    layoutHeader();
}

void T9Keyboard::refreshChinese()
{
    if (m_mode != Chinese)
        return;

    m_comps = m_engine->compositions(m_input);
    m_cands.clear();
    if (m_engine->isReady() && !m_input.isEmpty())
        m_cands = m_engine->candidates(m_input, m_locked, 60);

    m_compBar->setItems(m_comps);
    int lockedIndex = -1;
    for (int i = 0; i < m_comps.size() && !m_locked.isEmpty(); ++i) {
        if (QString(m_comps.at(i)).remove(QLatin1Char('\'')) == m_locked) {
            lockedIndex = i;
            break;
        }
    }
    m_compBar->setHighlight(lockedIndex);

    QStringList words;
    words.reserve(m_cands.size());
    for (const T9Candidate &c : m_cands)
        words.append(c.word);
    m_candBar->setItems(words);
    m_candBar->setPlaceholder(!m_input.isEmpty() && !m_engine->isReady()
                                  ? tr("词库加载中…") : QString());
    layoutHeader();
}

void T9Keyboard::onCompositionClicked(int index)
{
    if (m_mode == English) {
        // 英文：组合栏是字母直选，点一个上屏一个，数字序列作废
        const QStringList items = m_compBar->items();
        if (index < 0 || index >= items.size())
            return;
        commitEnglishItem(items.at(index), false);
        return;
    }
    if (m_mode != Chinese || index < 0 || index >= m_comps.size())
        return;
    // 点组合栏 = 锁定拼音过滤候选；再点一次同一项解除
    const QString py = QString(m_comps.at(index)).remove(QLatin1Char('\''));
    m_locked = m_locked == py ? QString() : py;
    refreshChinese();
}

void T9Keyboard::onCandidateClicked(int index)
{
    if (index < 0)
        return;
    if (m_mode == Chinese) {
        if (index >= m_cands.size())
            return;
        const T9Candidate chosen = m_cands.at(index);
        commitText(chosen.word);
        // 扣掉该词占用的数字，剩余数字继续出候选（可连续选词）
        m_input = T9PinyinEngine::consume(m_input, chosen.digitCount);
        m_locked.clear();
        refreshChinese();
        return;
    }
    if (m_mode != English)
        return;
    const QStringList items = m_candBar->items();
    if (index >= items.size())
        return;
    // 密码场景字母并入候选栏：前 m_engWordCount 项是词，其余是字母
    commitEnglishItem(items.at(index), index < m_engWordCount);
}

bool T9Keyboard::commitFirstCandidate()
{
    if (m_input.isEmpty())
        return false;
    if (!m_cands.isEmpty())
        onCandidateClicked(0);
    return true;
}

void T9Keyboard::onPunctClicked(int index)
{
    const QStringList list = punctuation();
    if (index < 0 || index >= list.size())
        return;
    if (m_mode == Chinese) {
        commitFirstCandidate();
        resetComposition();
    } else {
        learnPendingWord();
        m_engInput.clear();
        refreshEnglish();
    }
    commitText(list.at(index));
}

void T9Keyboard::onSymbolClicked(int index)
{
    const QStringList page = symbolPage();
    if (index >= 0 && index < page.size()) {
        learnPendingWord();
        commitText(page.at(index));
    }
}
