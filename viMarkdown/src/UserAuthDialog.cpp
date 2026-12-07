#include "UserAuthDialog.h"

UserAuthDialog::UserAuthDialog(QWidget *parent, int userType, bool authenticated, int passwordLen)
	: QDialog(parent)
	, ui(new Ui::UserAuthDialogClass())
	, m_userType(userType)
	, m_authenticated(authenticated)
{
	ui->setupUi(this);
	connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &UserAuthDialog::accept);
	connect(ui->radioButton_commercial, &QRadioButton::toggled, ui->label, &QWidget::setEnabled);
	ui->label->setEnabled(m_userType == UT_COMMERCIAL);
	switch (m_userType) {
	case UT_STUDENT:       ui->radioButton_student->setChecked(true);       break;
	case UT_NONCOMMERCIAL: ui->radioButton_noncommercial->setChecked(true); break;
	case UT_COMMERCIAL:    ui->radioButton_commercial->setChecked(true);    break;
	default:               ui->radioButton_trial->setChecked(true);         break;
	}
	//	認証済み時は保存した文字数ぶんダミー文字をセットして ● を表示し、編集不可にする
	ui->lineEdit->setText((authenticated && passwordLen > 0) ? QString(passwordLen, u'*') : QString());
	ui->lineEdit->setEnabled(m_userType == UT_COMMERCIAL && !authenticated);
	connect(ui->radioButton_commercial, &QRadioButton::toggled, this, [this](bool checked) {
		ui->lineEdit->setEnabled(checked && !m_authenticated);
	});
	connect(ui->radioButton_student, &QRadioButton::toggled, this, &UserAuthDialog::onModified);
	connect(ui->radioButton_noncommercial, &QRadioButton::toggled, this, &UserAuthDialog::onModified);
	connect(ui->radioButton_commercial, &QRadioButton::toggled, this, &UserAuthDialog::onModified);
	connect(ui->radioButton_trial, &QRadioButton::toggled, this, &UserAuthDialog::onModified);
	connect(ui->lineEdit, &QLineEdit::textChanged, this, &UserAuthDialog::onModified);
	updateMessLabel();
}

UserAuthDialog::~UserAuthDialog()
{
	delete ui;
}

void UserAuthDialog::onModified()
{
	//	種別またはパスワード欄が変更されたら、認証済み表示を取り下げてダミー表示をクリア
	if (m_authenticated) {
		m_authenticated = false;
		ui->lineEdit->clear();
	}
	ui->lineEdit->setEnabled(ui->radioButton_commercial->isChecked());
	updateMessLabel();
}

void UserAuthDialog::updateMessLabel()
{
	if (m_authenticated)
		ui->messLabel->setText(tr("You are already authenticated."));
	else if (ui->radioButton_commercial->isChecked())
		ui->messLabel->setText(tr("Please enter the password."));
	else
		ui->messLabel->setText(tr("If you purchased a license, authenticate as Commercial use."));
}

void UserAuthDialog::accept()
{
	if (ui->radioButton_student->isChecked())
		m_userType = UT_STUDENT;
	else if (ui->radioButton_noncommercial->isChecked())
		m_userType = UT_NONCOMMERCIAL;
	else if (ui->radioButton_commercial->isChecked())
		m_userType = UT_COMMERCIAL;
	else
		m_userType = UT_TRIAL;
	QDialog::accept();
}
