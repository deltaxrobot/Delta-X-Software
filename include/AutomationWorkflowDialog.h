#pragma once
#include "AutomationWorkflow.h"
#include <QDialog>
#include <functional>
#include <memory>
class AutomationSetupDialog;

class AutomationWorkflowDialog final : public QDialog
{
    Q_OBJECT
  public:
    using OperationEditor = std::function<AutomationSetupDialog*(QWidget*)>;
    explicit AutomationWorkflowDialog(const QString& project, OperationEditor editor,
                                      QWidget* parent = nullptr);
    ~AutomationWorkflowDialog() override;
    Automation::Workflow::Document document() const;
    Automation::Build result() const;
    void setDocument(const Automation::Workflow::Document&);
    void importRecipe(const Automation::Recipe&);
    void persistDraft();
    void setCalibrationContextProvider(std::function<QJsonObject()>);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
