#include "MonasteryEditor.h"

#include <QVBoxLayout>
#include <QMenu>
#include <QAction>
#include <QWebEngineView>
#include <QWebEnginePage>
#include <QWebEngineSettings>
#include <QWebEngineProfile>
#include <QEventLoop>
#include <QTimer>
#include <memory>
#include <QPointer>
#include <QDateTime>
// LITE_PATCH
#include <QVariant>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDebug>
#include <QRegularExpression>

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QVariantMap>

struct FontProbe {
    QString family;
    int pt = 0;
    QString caretFamily;
    int caretPt = 0;
    QString block;
    bool found = false;
};

static FontProbe parseFontProbe(const QVariant &result)
{
    QVariantMap m = result.toMap();
    if (m.isEmpty() && result.canConvert<QString>()) {
        const QString s = result.toString().trimmed();
        if (s.startsWith(QLatin1Char('{'))) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(s.toUtf8(), &err);
            if (err.error == QJsonParseError::NoError)
                m = doc.object().toVariantMap();
        }
    }
    FontProbe p;
    p.family = m.value(QStringLiteral("family")).toString().trimmed();
    p.pt = m.value(QStringLiteral("pt")).toInt();
    p.caretFamily = m.value(QStringLiteral("caretFamily")).toString().trimmed();
    p.caretPt = m.value(QStringLiteral("caretPt")).toInt();
    p.block = m.value(QStringLiteral("block")).toString().trimmed().toLower();
    p.found = m.value(QStringLiteral("found")).toBool();
    if (p.caretFamily.isEmpty())
        p.caretFamily = p.family;
    if (p.caretPt <= 0)
        p.caretPt = p.pt;
    return p;
}


static QString jsStringLiteral(const QString &value)
{
    const QByteArray json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(json.mid(1, json.size() - 2));
}

bool MonasteryEditor::htmlIsEmpty(const QString &html)
{
    const QChar *p = html.constData();
    const int n = html.size();
    bool inTag = false;
    for (int i = 0; i < n; ++i) {
        const QChar c = p[i];
        if (inTag) {
            if (c == QLatin1Char('>'))
                inTag = false;
            continue;
        }
        if (c == QLatin1Char('<')) {
            inTag = true;
            continue;
        }
        if (c == QLatin1Char('&')) {
            if (i + 5 < n && html.mid(i, 6).compare(QLatin1String("&nbsp;"), Qt::CaseInsensitive) == 0) {
                i += 5;
                continue;
            }
            if (i + 5 < n && html.mid(i, 6) == QLatin1String("&#160;")) {
                i += 5;
                continue;
            }
            if (i + 6 < n && html.mid(i, 7) == QLatin1String("&#8203;")) {
                i += 6;
                continue;
            }
            return false;
        }
        const ushort u = c.unicode();
        if (u > 32 && u != 0x00A0 && u != 0x200B && !c.isSpace())
            return false;
    }
    return true;
}

static bool htmlLooksEmpty(const QString &html)
{
    return MonasteryEditor::htmlIsEmpty(html);
}

MonasteryEditor::MonasteryEditor(QWidget *parent) : QWidget(parent)
{
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(0);

    m_webView = new QWebEngineView(this);

    QWebEnginePage *page = m_webView->page();
    QWebEngineSettings *settings = page->settings();
    settings->setAttribute(QWebEngineSettings::JavascriptEnabled, true);
    settings->setAttribute(QWebEngineSettings::FocusOnNavigationEnabled, true);
    settings->setAttribute(QWebEngineSettings::PluginsEnabled, false);
    settings->setAttribute(QWebEngineSettings::AutoLoadImages, true);
    settings->setAttribute(QWebEngineSettings::PrintElementBackgrounds, false);

    // Qt WebEngine / Chromium spellcheck (needs en-US.bdic on QTWEBENGINE_DICTIONARIES_PATH).
    {
        QWebEngineProfile *profile = page->profile();
        profile->setSpellCheckEnabled(true);
        profile->setSpellCheckLanguages({QStringLiteral("en-US")});
        // lite: local qrc page; keep caches tiny and in memory
        profile->setHttpCacheType(QWebEngineProfile::MemoryHttpCache);
        profile->setHttpCacheMaximumSize(4 * 1024 * 1024);
        profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
        qInfo().nospace()
            << "spellcheck: enabled=" << profile->isSpellCheckEnabled()
            << " languages=" << profile->spellCheckLanguages()
            << " dictPath=" << qgetenv("QTWEBENGINE_DICTIONARIES_PATH");
    }

    m_webView->load(QUrl("qrc:/editor.html"));
    m_webView->setStyleSheet("QWebEngineView { background: #3C2F2F; border: none; }");
    m_webView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_webView, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QMenu *menu = createEditorContextMenu();
        if (!menu)
            return;
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(m_webView->mapToGlobal(pos));
    });

    layout->addWidget(m_webView);
    setLayout(layout);

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(1500);  // lite: was 900 ms
    connect(m_pollTimer, &QTimer::timeout, this, &MonasteryEditor::pollEditorState);

    connect(page, &QWebEnginePage::loadFinished, this, [this](bool ok) {
        m_isLoaded = ok;
        if (ok) {
            if (m_hasPendingTheme) {
                m_hasPendingTheme = false;
                applyThemeNow(m_pendingTheme);
            }
            m_webView->page()->runJavaScript(
                "var ed = document.getElementById('editor');"
                "if (ed && !ed.innerHTML.trim()) { ed.innerHTML = '<p></p>'; }"
            );
            m_pollTimer->start();
            applyPendingHtml();
            pollEditorState();
        }
        emit ready(ok);
    });
}

void MonasteryEditor::considerHtmlCache(const QString &html)
{
    if (htmlLooksEmpty(html))
        return;
    m_cachedHtml = html;
}

void MonasteryEditor::handleFontProbeResult(const QVariant &result)
{
    if (!result.isValid() || result.isNull())
        return;
    const FontProbe p = parseFontProbe(result);
    if (!p.block.isEmpty() && p.block != m_cachedSelBlock) {
        m_cachedSelBlock = p.block;
        emit selectionStyleChanged(p.block);
    }
    if (p.family.isEmpty() && p.pt <= 0)
        return;
    if (p.family == m_cachedSelFamily && p.pt == m_cachedSelPt)
        return;
    m_cachedSelFamily = p.family;
    m_cachedSelPt = p.pt;
    emit selectionFontChanged(p.family, p.pt);
}

void MonasteryEditor::pollEditorState()
{
    if (!m_isLoaded)
        return;
    // lite: skip work while hidden/minimized; one JS round-trip for word count, dirty,
    // revision, and (when caret moved) selection font; only copy innerHTML when revision
    // actually changed (throttled to 3 s while dirty or 30 s while clean).
    if (!isVisible() || (window() && window()->isMinimized()))
        return;
    const bool wantSel = m_webView->hasFocus()
        || (m_webView->focusProxy() && m_webView->focusProxy()->hasFocus());
    m_webView->page()->runJavaScript(
        wantSel
            ? QStringLiteral("typeof pollEditorSnapshot==='function'?pollEditorSnapshot(true):[(typeof getWordCount==='function'?getWordCount():0),!!window.monasteryDirty,window._monasteryRev||0,null]")
            : QStringLiteral("typeof pollEditorSnapshot==='function'?pollEditorSnapshot(false):[(typeof getWordCount==='function'?getWordCount():0),!!window.monasteryDirty,window._monasteryRev||0,null]"),
        [this, guard = QPointer<MonasteryEditor>(this)](const QVariant &result) {
        if (!guard) return;
            const QVariantList l = result.toList();
            if (l.size() < 2)
                return;
            const int count = l.at(0).toInt();
            if (count != m_cachedWordCount) {
                m_cachedWordCount = count;
                emit wordCountChanged(count);
            }
            const bool dirty = l.at(1).toBool();
            if (dirty != m_dirty) {
                m_dirty = dirty;
                emit dirtyChanged(m_dirty);
            }
            const qint64 rev = (l.size() >= 3) ? l.at(2).toLongLong() : -1;
            if (l.size() >= 4 && l.at(3).isValid() && !l.at(3).isNull())
                handleFontProbeResult(l.at(3));

            const bool revChanged = (rev < 0) || (rev != m_lastPulledHtmlRev);
            if (!revChanged)
                return;
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 age = now - m_lastHtmlPullMs;
            if ((dirty && age >= 3000) || age >= 30000 || m_lastPulledHtmlRev < 0) {
                m_lastHtmlPullMs = now;
                m_lastPulledHtmlRev = rev;
                m_webView->page()->runJavaScript(
                    "document.getElementById('editor') ? document.getElementById('editor').innerHTML : '';",
                    [this, guard](const QVariant &r) {
                        if (!guard) return;
                        considerHtmlCache(r.toString());
                    });
            }
        });
}

void MonasteryEditor::pollSelectionFont()
{
    if (!m_isLoaded)
        return;
    m_webView->page()->runJavaScript(
        QStringLiteral("typeof getSelectionFont==='function'?getSelectionFont():null"),
        [this, guard = QPointer<MonasteryEditor>(this)](const QVariant &result) {
            if (!guard) return;
            handleFontProbeResult(result);
        });
}

void MonasteryEditor::requestHeadingFont(const std::function<void(const QString &, int,
                                                                 const QString &, int,
                                                                 bool)> &callback)
{
    if (!m_isLoaded) {
        if (callback)
            callback(QString(), 0, QString(), 0, false);
        return;
    }
    m_webView->page()->runJavaScript(
        QStringLiteral("typeof getHeadingFont==='function'?getHeadingFont():null"),
        [callback](const QVariant &result) {
            const FontProbe p = parseFontProbe(result);
            if (callback)
                callback(p.family, p.pt, p.caretFamily, p.caretPt, p.found);
        });
}


void MonasteryEditor::insertChecklist()
{
    if (!m_isLoaded) return;
    m_webView->page()->runJavaScript(QStringLiteral("insertChecklist();"));
    markDirty();
}

void MonasteryEditor::insertTable(int rows, int cols, bool withHeader)
{
    if (!m_isLoaded) return;
    m_webView->page()->runJavaScript(
        QStringLiteral("if (typeof insertTable==='function') insertTable(%1,%2,%3);")
            .arg(rows).arg(cols).arg(withHeader ? QStringLiteral("true") : QStringLiteral("false")));
    markDirty();
}

void MonasteryEditor::tableOperation(const QString &op, const std::function<void(bool ok)> &callback)
{
    if (!m_isLoaded) {
        if (callback) callback(false);
        return;
    }
    m_webView->page()->runJavaScript(
        QStringLiteral("typeof tableOp==='function'?tableOp(%1):false").arg(jsStringLiteral(op)),
        [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            if (!guard) return;
            const bool ok = v.toBool();
            if (ok)
                markDirty();
            if (callback)
                callback(ok);
        });
}

QMenu *MonasteryEditor::createEditorContextMenu()
{
    QMenu *menu = nullptr;
    if (m_webView->lastContextMenuRequest())
        menu = m_webView->createStandardContextMenu();
    if (!menu) {
        menu = new QMenu(this);
        if (QAction *cutAct = m_webView->pageAction(QWebEnginePage::Cut))
            menu->addAction(cutAct);
        if (QAction *copyAct = m_webView->pageAction(QWebEnginePage::Copy))
            menu->addAction(copyAct);
        if (QAction *pasteAct = m_webView->pageAction(QWebEnginePage::Paste))
            menu->addAction(pasteAct);
        menu->addSeparator();
        if (QAction *selAllAct = m_webView->pageAction(QWebEnginePage::SelectAll))
            menu->addAction(selAllAct);
    }

    QAction *rawUndo = m_webView->pageAction(QWebEnginePage::Undo);
    QAction *rawRedo = m_webView->pageAction(QWebEnginePage::Redo);

    QAction *customUndo = new QAction(tr("Undo"), menu);
    customUndo->setObjectName(QStringLiteral("monasteryContextUndo"));
    customUndo->setShortcut(QKeySequence::Undo);
    connect(customUndo, &QAction::triggered, this, [this]() {
        execCommand(QStringLiteral("undo"));
    });

    QAction *customRedo = new QAction(tr("Redo"), menu);
    customRedo->setObjectName(QStringLiteral("monasteryContextRedo"));
    customRedo->setShortcut(QKeySequence::Redo);
    connect(customRedo, &QAction::triggered, this, [this]() {
        execCommand(QStringLiteral("redo"));
    });

    const QList<QAction *> acts = menu->actions();
    bool insertedUndo = false;
    bool insertedRedo = false;
    for (QAction *a : acts) {
        if (rawUndo && a == rawUndo) {
            menu->insertAction(a, customUndo);
            menu->removeAction(a);
            insertedUndo = true;
        } else if (rawRedo && a == rawRedo) {
            menu->insertAction(a, customRedo);
            menu->removeAction(a);
            insertedRedo = true;
        }
    }
    if (!insertedUndo || !insertedRedo) {
        QAction *first = menu->actions().isEmpty() ? nullptr : menu->actions().first();
        if (!insertedUndo)
            menu->insertAction(first, customUndo);
        if (!insertedRedo)
            menu->insertAction(first, customRedo);
        if (first)
            menu->insertSeparator(first);
    }
    return menu;
}

/* FORK:quire-pagebreak BEGIN */
void MonasteryEditor::insertPageBreak()
{
    if (!m_isLoaded) return;
    m_webView->page()->runJavaScript(QStringLiteral("insertPageBreak();"));
    markDirty();
}
/* FORK:quire-pagebreak END */

void MonasteryEditor::execCommand(const QString &cmd, const QString &value)
{
    if (!m_isLoaded) return;

    QString js;
    if (value.isEmpty()) {
        js = QString("execCommand(%1);").arg(jsStringLiteral(cmd));
    } else {
        js = QString("execCommand(%1, %2);").arg(jsStringLiteral(cmd), jsStringLiteral(value));
    }
    m_webView->page()->runJavaScript(js + "window.monasteryDirty = true;");
    markDirty();
}

QString MonasteryEditor::getHtml()
{
    if (m_isLoaded)
        fetchHtml([](const QString &) {});
    return m_cachedHtml;
}

void MonasteryEditor::fetchHtml(const std::function<void(const QString &)> &callback)
{
    if (!m_isLoaded) {
        if (callback)
            callback(m_cachedHtml);
        return;
    }

    m_webView->page()->runJavaScript(
        "document.getElementById('editor') ? document.getElementById('editor').innerHTML : '';",
        [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
        if (!guard) return;
            const QString html = v.toString();
            considerHtmlCache(html);
            if (callback)
                callback(htmlLooksEmpty(html) ? m_cachedHtml : html);
        });
}

void MonasteryEditor::fetchHtmlIfDirtySince(
    qint64 lastSavedRev,
    const std::function<void(bool changed, qint64 rev, const QString &html)> &callback)
{
    if (!m_isLoaded) {
        if (callback)
            callback(false, lastSavedRev, QString());
        return;
    }
    const QString js = QStringLiteral(
        "(function(){ var d=!!window.monasteryDirty, r=window._monasteryRev||0; "
        "if (!d || r === %1) return [false, r, '']; "
        "var ed=document.getElementById('editor'); return [true, r, ed ? ed.innerHTML : '']; })()")
        .arg(lastSavedRev);
    m_webView->page()->runJavaScript(
        js,
        [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            if (!guard) return;
            const QVariantList l = v.toList();
            if (l.size() < 3 || !l.at(0).toBool()) {
                if (callback)
                    callback(false, l.size() >= 2 ? l.at(1).toLongLong() : -1, QString());
                return;
            }
            const qint64 rev = l.at(1).toLongLong();
            const QString html = l.at(2).toString();
            considerHtmlCache(html);
            m_lastPulledHtmlRev = rev;
            m_lastHtmlPullMs = QDateTime::currentMSecsSinceEpoch();
            if (callback)
                callback(true, rev, htmlLooksEmpty(html) ? m_cachedHtml : html);
        });
}

void MonasteryEditor::applyPendingHtml()
{
    if (!m_hasPendingHtml || !m_isLoaded)
        return;
    m_hasPendingHtml = false;
    m_setHtmlAttempts = 0;
    const QString html = m_pendingHtml;
    m_pendingHtml.clear();
    setHtml(html);
}

void MonasteryEditor::setHtml(const QString &html)
{
    m_cachedHtml = html;
    if (!m_isLoaded) {
        // lite: keep only the latest content; loadFinished applies it. A capped,
        // backed-off retry (80 ms -> 500 ms, max 40 tries ~= 15 s) covers a missed signal
        // instead of re-queuing a full copy of the document every 80 ms forever.
        m_pendingHtml = html;
        const bool firstQueue = !m_hasPendingHtml;
        m_hasPendingHtml = true;
        if (firstQueue)
            m_setHtmlAttempts = 0;
        if (m_setHtmlAttempts < 40) {
            const int delay = qMin(500, 80 << qMin(m_setHtmlAttempts, 3));
            ++m_setHtmlAttempts;
            QTimer::singleShot(delay, this, [this]() { applyPendingHtml(); if (m_hasPendingHtml && !m_isLoaded) setHtml(m_pendingHtml); });
        }
        return;
    }

    m_webView->page()->runJavaScript(QString("setContent(%1);").arg(jsStringLiteral(html)));
    QTimer::singleShot(80, this, [this]() { pollSelectionFont(); });
}

int MonasteryEditor::getWordCount()
{
    return m_cachedWordCount;
}

void MonasteryEditor::requestWordCount(const std::function<void(int)> &callback)
{
    if (!m_isLoaded) {
        if (callback)
            callback(m_cachedWordCount);
        return;
    }
    m_webView->page()->runJavaScript("getWordCount();", [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
        if (!guard) return;
        m_cachedWordCount = v.toInt();
        if (callback)
            callback(m_cachedWordCount);
    });
}

bool MonasteryEditor::queryDirtyNow()
{
    if (!m_isLoaded)
        return m_dirty;

    // UAF fix: the JS callback can arrive after the 2 s safety timeout returned
    // from this frame; it must not touch stack locals. Share state by value.
    struct State { bool done = false; bool result = false; QPointer<QEventLoop> loop; };
    auto st = std::make_shared<State>();
    st->result = m_dirty;
    QEventLoop loop;
    st->loop = &loop;
    QTimer safety;
    safety.setSingleShot(true);
    QObject::connect(&safety, &QTimer::timeout, &loop, &QEventLoop::quit);

    m_webView->page()->runJavaScript("!!window.monasteryDirty;",
        [st, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            st->result = v.toBool();
            st->done = true;
            if (guard)
                guard->m_dirty = st->result;
            if (st->loop)
                st->loop->quit();
        });

    if (!st->done) {
        safety.start(2000);
        loop.exec();
    }
    return st->result;
}

void MonasteryEditor::markClean()
{
    m_dirty = false;
    if (m_isLoaded)
        m_webView->page()->runJavaScript("if (typeof markClean === 'function') markClean(); else window.monasteryDirty = false;");
    emit dirtyChanged(false);
}

void MonasteryEditor::markDirty()
{
    if (!m_dirty) {
        m_dirty = true;
        emit dirtyChanged(true);
    }
    if (m_isLoaded)
        m_webView->page()->runJavaScript("window.monasteryDirty = true;");
}

void MonasteryEditor::applyFontSize(int pointSize)
{
    if (!m_isLoaded) return;
    m_webView->page()->runJavaScript(QString("applyFontSize(%1);").arg(pointSize));
    markDirty();
}

void MonasteryEditor::applyFontFamily(const QString &name)
{
    if (!m_isLoaded) return;
    m_webView->page()->runJavaScript(QString("applyFontFamily(%1);").arg(jsStringLiteral(name)));
    markDirty();
}

void MonasteryEditor::applyBlockStyle(const QString &tag, const std::function<void(bool applied)> &callback)
{
    if (!m_isLoaded) {
        if (callback) callback(false);
        return;
    }
    m_webView->page()->runJavaScript(
        QStringLiteral("typeof applyBlockStyle==='function'?applyBlockStyle(%1):false").arg(jsStringLiteral(tag)),
        [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            if (!guard) return;
            const bool applied = v.toBool();
            if (applied)
                markDirty();
            if (callback)
                callback(applied);
        });
}

void MonasteryEditor::findText(const QString &needle, bool backward, bool matchCase,
                               const std::function<void(bool found, int index, int total)> &callback)
{
    if (!m_isLoaded || needle.isEmpty()) {
        if (callback) callback(false, 0, 0);
        return;
    }
    const QString js = QStringLiteral("typeof findAndSelect==='function'?findAndSelect(%1,%2,%3):{found:false,index:0,total:0}")
        .arg(jsStringLiteral(needle),
             backward ? QStringLiteral("true") : QStringLiteral("false"),
             matchCase ? QStringLiteral("true") : QStringLiteral("false"));
    m_webView->page()->runJavaScript(
        js,
        [callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            if (!guard) return;
            const QVariantMap m = v.toMap();
            if (callback)
                callback(m.value(QStringLiteral("found")).toBool(),
                         m.value(QStringLiteral("index")).toInt(),
                         m.value(QStringLiteral("total")).toInt());
        });
}

void MonasteryEditor::replaceCurrent(const QString &needle, const QString &replacement, bool matchCase,
                                     const std::function<void(int replaced, int remaining, int index)> &callback)
{
    if (!m_isLoaded || needle.isEmpty()) {
        if (callback) callback(0, 0, 0);
        return;
    }
    const QString js = QStringLiteral("typeof replaceCurrent==='function'?replaceCurrent(%1,%2,%3):{replaced:0,remaining:0,index:0}")
        .arg(jsStringLiteral(needle),
             jsStringLiteral(replacement),
             matchCase ? QStringLiteral("true") : QStringLiteral("false"));
    m_webView->page()->runJavaScript(
        js,
        [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            if (!guard) return;
            const QVariantMap m = v.toMap();
            const int rep = m.value(QStringLiteral("replaced")).toInt();
            if (rep > 0)
                markDirty();
            if (callback)
                callback(rep,
                         m.value(QStringLiteral("remaining")).toInt(),
                         m.value(QStringLiteral("index")).toInt());
        });
}

void MonasteryEditor::replaceAll(const QString &needle, const QString &replacement, bool matchCase,
                                 const std::function<void(int replaced)> &callback)
{
    if (!m_isLoaded || needle.isEmpty()) {
        if (callback) callback(0);
        return;
    }
    const QString js = QStringLiteral("typeof replaceAllText==='function'?replaceAllText(%1,%2,%3):{replaced:0}")
        .arg(jsStringLiteral(needle),
             jsStringLiteral(replacement),
             matchCase ? QStringLiteral("true") : QStringLiteral("false"));
    m_webView->page()->runJavaScript(
        js,
        [this, callback, guard = QPointer<MonasteryEditor>(this)](const QVariant &v) {
            if (!guard) return;
            const int rep = v.toMap().value(QStringLiteral("replaced")).toInt();
            if (rep > 0)
                markDirty();
            if (callback)
                callback(rep);
        });
}

void MonasteryEditor::refreshHighlighter()
{
    // Re-assert Qt WebEngine profile spellcheck (contenteditable has spellcheck="true").
    // Hunspell remains linked for later dictionary work; underlines use Chromium .bdic.
    if (!m_webView || !m_webView->page() || !m_webView->page()->profile())
        return;
    QWebEngineProfile *profile = m_webView->page()->profile();
    profile->setSpellCheckEnabled(true);
    if (profile->spellCheckLanguages().isEmpty())
        profile->setSpellCheckLanguages({QStringLiteral("en-US")});
}

void MonasteryEditor::applyTheme(const Theme &t)
{
    const QString desk = t.desk.isEmpty() ? t.chromeBg : t.desk;
    m_webView->setStyleSheet(QStringLiteral("QWebEngineView { background: %1; border: none; }").arg(desk));

    if (!m_isLoaded) {
        m_pendingTheme = t;
        m_hasPendingTheme = true;
        return;
    }
    m_hasPendingTheme = false;
    applyThemeNow(t);
}

void MonasteryEditor::applyThemeNow(const Theme &t)
{
    const QString js = QStringLiteral(
        "if (typeof applyTheme === 'function') applyTheme({"
        "id: %1, name: %2, pageBg: %3, pageText: %4, desk: %5,"
        "selectionBg: %6, selectionFg: %7, editorFont: %8, pageAsObject: %9"
        "});")
        .arg(jsStringLiteral(t.id),
             jsStringLiteral(t.name),
             jsStringLiteral(t.pageBg),
             jsStringLiteral(t.pageText),
             jsStringLiteral(t.desk),
             jsStringLiteral(t.selectionBg),
             jsStringLiteral(t.selectionFg),
             jsStringLiteral(t.editorFont),
             t.pageAsObject ? QStringLiteral("true") : QStringLiteral("false"));
    m_webView->page()->runJavaScript(js);
}
