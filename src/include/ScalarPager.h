#pragma once

#include <QString>
#include <QWidget>
#include <cstddef>

class QLabel;
class QToolButton;

// Space with this modifier steps back through the fields. Qt reads Cmd as Ctrl on macOS,
// where Cmd+Space and Ctrl+Space are system shortcuts, so Option there.
#ifdef __APPLE__
constexpr Qt::KeyboardModifier kStepBackModifier = Qt::AltModifier;
#else
constexpr Qt::KeyboardModifier kStepBackModifier = Qt::ControlModifier;
#endif

enum class SpaceAction { PlayPause, NextField, PreviousField };

// What Space does with these modifiers held: with kStepBackModifier it steps back through
// the fields. Otherwise, in a time series, it plays and pauses and Shift+Space steps to
// the next field; without one, it steps to the next field.
SpaceAction spaceAction(Qt::KeyboardModifiers modifiers, bool timeSeries);

// Where the pager sits: in a capsule of its own at the bottom of the view, or at the left
// of the playback bar, where Space plays and Shift+Space steps to the next field.
enum class PagerPlacement { Capsule, PlaybackBar };

// Pages through a pane's fields: previous/next buttons around the name of the field
// shown, its kind under it and its position in a badge, at the capsule's right or after
// the kind in the playback bar. The name is a button that asks for the list of every
// field, where the pane's fields are chosen, and a last button asks for the exploded
// view: every field at once.
//
// Intent-only like PlaybackBar: it emits stepRequested, listRequested and explodeRequested
// and shows what setPage and setExploded push back.
class ScalarPager : public QWidget {
  Q_OBJECT
public:
  // space is what plain Space does where the pager shows (see spaceAction), which decides
  // the key its next button names.
  ScalarPager(PagerPlacement placement, SpaceAction space, QWidget* parent = nullptr);

  // position counts fields from 1; 0 is the plain-geometry page. detail is the
  // page's kind, e.g. "Points · continuous". A count of 0 is for several fields shown
  // at once, which have no position and nothing to step to.
  void setPage(const QString& title, const QString& detail, int position, int count);

  // Whether the pane shows every field, and whether it has several to show.
  void setExploded(bool exploded, bool several);

  QSize fitWidth(int width);

  // An accent outline on the capsule of the pane keys act on, among several panes.
  void setActive(bool active);

signals:
  void stepRequested(int step); // -1 previous, +1 next
  void listRequested();
  void explodeRequested(); // every field at once, or back to one

private:
  void fitName(); // the name button to the labels laid out inside it

  PagerPlacement placement_;
  QToolButton* previous_ = nullptr;
  QToolButton* next_ = nullptr;
  QToolButton* name_ = nullptr;
  QToolButton* explode_ = nullptr;
  QWidget* text_ = nullptr;
  QLabel* title_ = nullptr;
  QLabel* detail_ = nullptr;
  QLabel* position_ = nullptr;
  QString pageTitle_;
  QString pageDetail_;
  bool positioned_ = true; // the page has a place among the fields, for the badge
  int widthLimit_ = QWIDGETSIZE_MAX;
};
