#pragma once

#include <QDialog>

class QTextBrowser;

/**
 * @class HelpDialog
 * @brief Shows the user guide inside the application.
 *
 * ### Why this exists rather than a link to a website
 *
 * The guide is most needed exactly when remote access is not working, which is
 * sometimes the same thing as the network not working. Help that requires a working
 * internet connection to read is help that is missing when it is wanted.
 *
 * ### Why it renders Markdown rather than shipping HTML
 *
 * The file shown here is `docs/GUIDE.md` from the repository, compiled into the
 * binary as a resource. Qt renders Markdown natively — tables and all — so there is
 * one copy of the text, read by whoever browses the repository and by whoever presses
 * Help, and no build step in between.
 *
 * The alternative considered was shipping the `.md` beside the executable and asking
 * the system to open it. That was rejected because `.md` is associated with nothing
 * on a default Windows install, so for most owners it would have opened a file picker
 * asking which application to use.
 */
class HelpDialog : public QDialog
{
    Q_OBJECT

public:
    explicit HelpDialog(QWidget* parent = nullptr);

private:
    QTextBrowser* m_view = nullptr;
};
