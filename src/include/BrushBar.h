#pragma once

#include <QWidget>
#include <array>

class QAction;
class QButtonGroup;
class QFrame;
class QLabel;
class QSlider;
class QToolButton;

enum class AnnotationTool { Rotate, Paint, Erase };

/// Annotation tools and file actions. The legend owns label selection and editing.
class BrushBar : public QWidget {
  Q_OBJECT

public:
  static constexpr int kMaxRings = 15;

  BrushBar(QAction* undo, QAction* save, QAction* saveAs, QWidget* viewport);
  void setRings(int rings);
  void setTarget(const QString& field, bool canCompare, bool comparing);
  QSize fitWidth(int width);
  QRect compareAnchor() const;
  void setTool(AnnotationTool choice);
  AnnotationTool tool(Qt::MouseButton button = Qt::LeftButton) const;

signals:
  void ringsChosen(int rings);
  void toolChanged();
  void digitPressed(int digit);
  void compareRequested();
  void leaveRequested();

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  void hold(int key);

  std::array<QWidget*, 5> groups_;
  std::array<QFrame*, 4> separators_;
  QLabel* target_;
  QButtonGroup* tools_;
  QSlider* slider_;
  QLabel* reading_;
  QToolButton* compare_;
  QToolButton* saveButton_ = nullptr;
  int held_ = 0;
  AnnotationTool chosen_ = AnnotationTool::Rotate;
};
