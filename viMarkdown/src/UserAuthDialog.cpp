#include "UserAuthDialog.h"
#include "MainWindow.h"

extern Global g;

UserAuthDialog::UserAuthDialog(QWidget *parent, bool authenticated)
	: QDialog(parent)
	, ui(new Ui::UserAuthDialogClass())
	, m_authenticated(authenticated)
{
	ui->setupUi(this);
	connect(ui->buttonBox, &QDialogButtonBox::accepted, this, &UserAuthDialog::accept);
	connect(ui->radioButton_commercial, &QRadioButton::toggled, ui->label, &QWidget::setEnabled);
	ui->label->setEnabled(g.m_userType == UT_COMMERCIAL);
	switch (g.m_userType) {
	case UT_STUDENT:	ui->radioButton_student->setChecked(true);	break;
	case UT_NONCOMMERCIAL:	ui->radioButton_noncommercial->setChecked(true);	break;
	case UT_COMMERCIAL:	ui->radioButton_commercial->setChecked(true);	break;
	default:			ui->radioButton_trial->setChecked(true);	break;	//	UT_TRIAL
	}
	//	認証済み時は保存した文字数ぶんダミー文字をセットして ● を表示し、編集不可にする
	ui->lineEdit->setText((authenticated && g.m_authPasswordLen > 0) ? QString(g.m_authPasswordLen, u'*') : QString());
	ui->lineEdit->setEnabled(g.m_userType == UT_COMMERCIAL && !authenticated);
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
void UserAuthDialog::onModified() {
	//	種別またはパスワード欄が変更されたら、認証済み表示を取り下げてダミー表示をクリア
	if( m_authenticated ) {
		m_authenticated = false;
		ui->lineEdit->clear();
	}
	ui->lineEdit->setEnabled(ui->radioButton_commercial->isChecked());
	updateMessLabel();
}
void UserAuthDialog::updateMessLabel() {
	if( m_authenticated )
		ui->messLabel->setText(tr("You are already authenticated."));
	else if( ui->radioButton_commercial->isChecked() )
		ui->messLabel->setText(tr("Please enter the password."));
	else
		ui->messLabel->setText(tr("If you purchased a license, authenticate as Commercial use."));
}
void UserAuthDialog::accept() {
	//	undone; 商用利用の場合は、パスワードチェック
	//if( ユーザタイプが商用利用 && パスワードが不正 ) {
	//	パスワードが不正な旨の警告表示
	//	return;
	//}
	//	undone: ユーザタイプ保存
	if( ui->radioButton_student->isChecked() )
		g.m_userType = UT_STUDENT;
	else if( ui->radioButton_noncommercial->isChecked() )
		g.m_userType = UT_NONCOMMERCIAL;
	else if( ui->radioButton_commercial->isChecked() )
		g.m_userType = UT_COMMERCIAL;
	else
		g.m_userType = UT_TRIAL;
	QDialog::accept();
}
