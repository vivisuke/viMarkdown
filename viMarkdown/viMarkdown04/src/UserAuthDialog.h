#pragma once

#include <QDialog>
#include "ui_UserAuthDialog.h"

QT_BEGIN_NAMESPACE
namespace Ui { class UserAuthDialogClass; };
QT_END_NAMESPACE

enum {
	UT_STUDENT			= 0,	//	学生
	UT_NONCOMMERCIAL	= 1,	//	非商用ユーザ
	UT_COMMERCIAL		= 2,	//	商用ユーザ
	UT_TRIAL			= 3,	//	試用中
};

class UserAuthDialog : public QDialog
{
	Q_OBJECT

public:
	UserAuthDialog(QWidget *parent = nullptr, int userType = UT_TRIAL, bool authenticated = false, int passwordLen = 0);
	~UserAuthDialog();

	int userType() const { return m_userType; }
	QString password() const { return ui->lineEdit->text(); }
	bool isAuthenticated() const { return m_authenticated; }

	void onModified();

protected:
	void accept() override;
	void updateMessLabel();

private:
	Ui::UserAuthDialogClass *ui;
	int m_userType;
	bool m_authenticated;
};
