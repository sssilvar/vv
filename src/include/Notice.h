#pragma once

#include <QSize>
#include <QString>
#include <QWidget>
#include <chrono>
#include <functional>
#include <optional>

class QTimer;
class QToolButton;
class QVariantAnimation;

enum class NoticeKind {
  Info,  // what an action did, such as where it saved a file
  Error, // why an action did nothing; stays longer
  Busy,  // what is running, behind a spinner; stays until done()
};

/// A short message on a card at the top center of its parent that fades in, stays a
/// moment and fades out. It moves no other overlay, and a long text shortens in the
/// middle. Mouse events pass through it to what lies under it, unless it has a button.
class Notice : public QWidget {
  friend class UiTests; // measures the text in the font the notice paints it with

public:
  explicit Notice(QWidget* parent);

  /// Shows message in place of any notice still showing, for kind's time. action names a
  /// button after the text that runs run. A Busy notice waits behind the others and shows
  /// again after them.
  void post(const QString& message,
            NoticeKind kind,
            const QString& action = {},
            std::function<void()> run = {});

  /// Ends the Busy notice.
  void done();

  /// How long a notice of kind stays before it fades out: 2 s for Info, 5 s for Error.
  void setDuration(NoticeKind kind, std::chrono::milliseconds duration);

  /// Its top in the parent, under a bar along the parent's top.
  void setTop(int top);

  const QString& text() const {
    return shown_.text;
  }

  QSize sizeHint() const override;

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

private:
  struct Message {
    QString text;
    NoticeKind kind = NoticeKind::Info;
    QString action;
    std::function<void()> run;
  };

  void show(const Message& message);
  void place();
  QFont textFont() const;
  void fadeTo(double opacity, std::chrono::milliseconds duration);

  Message shown_;
  std::optional<Message> busy_;
  std::chrono::milliseconds infoDuration_{2000};
  std::chrono::milliseconds errorDuration_{5000};
  int top_ = 16;
  double opacity_ = 0.0;
  int spin_ = 0; // the spinner's turn, in degrees
  QToolButton* button_ = nullptr;
  QVariantAnimation* fade_ = nullptr;
  QTimer* hold_ = nullptr;
  QTimer* spinner_ = nullptr;
};
