#include "HelpDialog.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QScreen>
#include <QTextBrowser>
#include <QVBoxLayout>

HelpDialog::HelpDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("NestDrive — User Guide"));

    auto* layout = new QVBoxLayout(this);

    m_view = new QTextBrowser(this);

    // Links in the guide point at noip.com, tailscale.com and the like. Opened in the
    // real browser rather than followed inside this widget, which has no address bar,
    // no back button worth the name and no ability to log anybody in.
    m_view->setOpenExternalLinks(true);

    QFile guide(QStringLiteral(":/docs/GUIDE.md"));

    if (guide.open(QIODevice::ReadOnly | QIODevice::Text)) {
        // Rendered as Markdown, which Qt does natively including the tables the guide
        // leans on. Nothing is generated at build time: this is the same bytes as
        // docs/GUIDE.md in the repository.
        m_view->setMarkdown(QString::fromUtf8(guide.readAll()));
    } else {
        // Should not happen — the file is compiled in, so its absence means the
        // resource was dropped from the build rather than missing from the disk. Said
        // plainly instead of showing an empty window, because an empty help window
        // reads as "there is no help".
        m_view->setPlainText(
            tr("The user guide could not be loaded from this build.\n\n"
               "It is also available as docs/GUIDE.md wherever you obtained "
               "NestDrive."));
    }

    // Scrolled to the top. setMarkdown leaves the cursor at the end of the document,
    // and a help window that opens at the troubleshooting section is disconcerting.
    m_view->moveCursor(QTextCursor::Start);

    layout->addWidget(m_view);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    // Generous, because this is a document rather than a form: the tables in it are
    // unreadable wrapped. Clamped to the screen so it still fits on a small laptop,
    // which is the machine most likely to be running this.
    resize(820, 720);

    if (const QScreen* display = screen()) {
        const QRect available = display->availableGeometry();
        resize(qMin(width(), available.width() - 80),
               qMin(height(), available.height() - 80));
    }
}
