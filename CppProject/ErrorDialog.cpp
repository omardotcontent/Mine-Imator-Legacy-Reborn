#include "ErrorDialog.hpp"
#include "Generated/Scripts.hpp"

#include <QApplication>
#include <QBoxLayout>
#include <QCoreApplication>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QTextEdit>
#include <QDesktopServices>
#include <QUrl>

namespace CppProject
{
	ErrorDialog::ErrorDialog(QString error)
	{
		QDialog::setWindowFlag(Qt::WindowContextHelpButtonHint, false);
		QDialog::setFixedSize(400, 400);
		QDialog::setStyleSheet("font-size: 12px;");

		QBoxLayout* mainLayout = new QVBoxLayout;
		mainLayout->setSpacing(12);

		mainLayout->addWidget(new QLabel("A fatal error has occurred!"));

		// Error
		QTextEdit* textArea = new QTextEdit;
		textArea->setReadOnly(true);
		textArea->setStyleSheet("font-family: Consolas");
		textArea->setPlainText(error + "\nVersion: " + mineimator_version_full + "\nOS: " + os_get());
		mainLayout->addWidget(textArea);

		// Report
		QLabel* text1 = new QLabel("An unexpected error occurred in Mine-Imator: Legacy Reborn. Please include the log file contents and steps to reproduce the issue (and the project folder if specific to a project) when reporting this bug.");
		text1->setWordWrap(true);
		mainLayout->addWidget(text1);

		QPushButton* button1 = new QPushButton("View log");
		button1->setFixedHeight(42);
		button1->connect(button1, &QPushButton::released, []() { QDesktopServices::openUrl(QUrl::fromLocalFile((QString)log_file)); });

		QLayout* buttonLayout = new QHBoxLayout;
		buttonLayout->addWidget(button1);
		mainLayout->addLayout(buttonLayout);

		QLabel* text2 = new QLabel("Unsaved work will be lost, however backups may be available in the project folder depending on your settings.");
		text2->setWordWrap(true);
		mainLayout->addWidget(text2);

		// Close
		QPushButton* button4 = new QPushButton("Restart");
		QPushButton* button5 = new QPushButton("Abort");
		button4->connect(button4, &QPushButton::released, [&]() {
			QProcess::startDetached(QCoreApplication::applicationFilePath(), QStringList());
			QDialog::close();
		});
		button5->connect(button5, &QPushButton::released, [&]() { QDialog::close(); });
		button4->setFixedSize(88, 28);
		button5->setFixedSize(88, 28);

		QLayout* buttonLayout2 = new QHBoxLayout;
		buttonLayout2->addWidget(button4);
		buttonLayout2->addWidget(button5);
		mainLayout->addLayout(buttonLayout2);
		mainLayout->setAlignment(buttonLayout2, Qt::AlignRight);

		QDialog::setLayout(mainLayout);
		QDialog::exec();
	}
}