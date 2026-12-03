/*
 *  Copyright (C) 2006-2026 Leandro Nini
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "gmeBackend.h"

#include "settings.h"
#include "utils.h"

#include <QComboBox>
#include <QDebug>
#include <QDial>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QGroupBox>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#  include <QStringConverter>
#  include <QStringDecoder>
#else
#  include <QTextCodec>
#endif

#include <string>

#define EXT "ay|gbs|gym|hes|kss|nsfe|nsf|sap|spc|vgm|vgz"

// ASMA path to STIL.
#define ASMA_STIL "/Docs/STIL.txt"

// ASMA path to BUGlist.
#define ASMA_BUGLIST "/Docs/Bugs.txt"

#define CREDITS "Game_Music_Emu library<br>Copyright \302\251 Shay Green, Michael Pyne."
#define LINK    "https://github.com/libgme/game-music-emu/"

const char gmeBackend::name[] = "Gme";

QStringList gmeBackend::m_ext;

inputConfig& gmeBackend::cfgFactory() { return gmeConfig::instance(); }

/*****************************************************************/

size_t gmeBackend::fillBuffer(void* buffer, const size_t bufferSize)
{
    if (gme_track_ended(m_emu))
        return 0;

    gme_play(m_emu, (bufferSize/2), (short*)buffer);
    return bufferSize;
}

/*****************************************************************/

void gmeConfig::loadSettings()
{
    m_settings.samplerate = load("Samplerate", 48000);
    m_settings.equalizer = load("Equalizer", false);
    m_settings.treble_dB = load("Treble dB", 0.0);
    m_settings.bass_freq = load("Bass freq", 90.0);
    m_settings.asmaPath = load("ASMA", QString());
    m_settings.encoding = load("Metadata encoding", QString());
}

void gmeConfig::saveSettings()
{
    save("Samplerate", m_settings.samplerate);
    save("Equalizer", m_settings.equalizer);
    save("Treble dB", m_settings.treble_dB);
    save("Bass freq", m_settings.bass_freq);
    save("ASMA", m_settings.asmaPath);
    save("Metadata encoding", m_settings.encoding);
}

/*****************************************************************/

bool gmeBackend::init()
{
#if GME_VERSION >= 0x000602
    gme_type_t const* types = gme_type_list();

    while (gme_type_t type = *types++)
    {
        m_ext << gme_type_extension(type);
    }
#else
    m_ext = QString(EXT).split("|");
#endif
    return true;
}

QStringList gmeBackend::ext() { return m_ext; }

gmeBackend::gmeBackend(const QString& fileName) :
    input(name),
    m_currentTrack(0)
#ifdef HAVE_STILVIEW
    , m_stil(nullptr)
#endif
{
    gme_type_t fileType;
    checkRetCode(gme_identify_file(fileName.toUtf8().constData(), &fileType));

    qDebug() << "System" << gme_type_system(fileType);

    m_emu = gme_new_emu(fileType, gmeConfig::instance().samplerate());
    if (m_emu == nullptr)
        throw loadError("Error creating gme emu");

    if (gmeConfig::instance().equalizer())
    {
        gme_equalizer_t eq;
        eq.bass   = gmeConfig::instance().bass_freq();
        eq.treble = gmeConfig::instance().treble_dB();
        gme_set_equalizer(m_emu, &eq);
    }

    checkRetCode(gme_load_file(m_emu, fileName.toUtf8().constData()));
    const char* w = gme_warning(m_emu);
    if (w)
        qWarning() << "Warning: " << w;
    checkRetCode(gme_start_track(m_emu, 0));

    QFileInfo fInfo(fileName);
    QString m3u = QString("%1/%2.m3u").arg(fInfo.canonicalPath()).arg(fInfo.completeBaseName());
    gme_load_m3u(m_emu, m3u.toLocal8Bit().constData());

    openAsma(gmeConfig::instance().asmaPath());

#ifdef HAVE_STILVIEW
    bool hasStilInfo = m_stil && !fInfo.suffix().compare("sap", Qt::CaseInsensitive);
    if (hasStilInfo)
    {
        const char* fName = fileName.toLocal8Bit().constData();
        qDebug("Retrieving STIL info");
        QString comment = QString::fromLatin1(m_stil->getAbsGlobalComment(fName));
        if (!comment.isEmpty())
            comment.append('\n');
        comment.append(QString::fromLatin1(m_stil->getAbsEntry(fName)));
#  if 0 // not supported
        QString bug = QString::fromLatin1(m_stil->getAbsBug(fName));
        if (!bug.isEmpty())
        {
            if (!comment.isEmpty())
                comment.append('\n');
            comment.append(bug);
        }
#  endif
        if (!comment.isEmpty())
        {
            m_metaData.addInfo(metaData::COMMENT, comment);
        }
    }
#endif

    getInfo();

    songLoaded(fileName);
}

gmeBackend::~gmeBackend()
{
    gme_delete(m_emu);

#ifdef HAVE_STILVIEW
    delete m_stil;
#endif
}

void gmeBackend::getInfo()
{
    gme_info_t *ti;
    const char* err = gme_track_info(m_emu, &ti, m_currentTrack);
    if (err)
    {
        qWarning() << "Warning: " << err;
        return;
    }

    QString title;
    QString artist;
    QString copyright;
    QString system;
    QString game;
    QString dumper;
    QString comment;

#if GME_VERSION >= 0x000606
    if (ti->isUtf8)
    {
        // metadata is UTF-8 (or ASCII)
        title     = QString::fromUtf8(ti->song);
        artist    = QString::fromUtf8(ti->author);
        copyright = QString::fromUtf8(ti->copyright);
        system    = QString::fromUtf8(ti->system);
        game      = QString::fromUtf8(ti->game);
        dumper    = QString::fromUtf8(ti->dumper);
        comment   = QString::fromUtf8(ti->comment);
    }
    else
#endif
    {
        // metadata is some unspecified ANSI codepage
        // use the configured one
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#  if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        auto toUtf16 = QStringDecoder(gmeConfig::instance().encoding());
#  else
        auto toUtf16 = QStringDecoder(gmeConfig::instance().encoding().toUtf8());
#  endif

        title     = toUtf16(QByteArray(ti->song));
        artist    = toUtf16(QByteArray(ti->author));
        copyright = toUtf16(QByteArray(ti->copyright));
        system    = toUtf16(QByteArray(ti->system));
        game      = toUtf16(QByteArray(ti->game));
        dumper    = toUtf16(QByteArray(ti->dumper));
        comment   = toUtf16(QByteArray(ti->comment));
#else
        QTextCodec *codec = QTextCodec::codecForName(gmeConfig::instance().encoding().toLatin1());

        title     = codec->toUnicode(QByteArray(ti->song));
        artist    = codec->toUnicode(QByteArray(ti->author));
        copyright = codec->toUnicode(QByteArray(ti->copyright));
        system    = codec->toUnicode(QByteArray(ti->system));
        game      = codec->toUnicode(QByteArray(ti->game));
        dumper    = codec->toUnicode(QByteArray(ti->dumper));
        comment   = codec->toUnicode(QByteArray(ti->comment));
#endif
    }

    m_metaData.addInfo(metaData::TITLE, title);
    m_metaData.addInfo(metaData::ARTIST, artist);
    m_metaData.addInfo(gettext("copyright"), copyright);
    m_metaData.addInfo(gettext("system"), system);
    m_metaData.addInfo(gettext("game"), game);
    m_metaData.addInfo(gettext("dumper"), dumper);

    QString stilComment = m_metaData.getInfo(metaData::COMMENT);
    if (stilComment.isEmpty())
        m_metaData.addInfo(metaData::COMMENT, comment);

    // length is -1 if unknown
    if (ti->length > 0)
    {
        setDuration(ti->length);
    }
    else if (ti->loop_length > 0)
    {
        const int startFade = ti->intro_length + ti->loop_length;
#if GME_VERSION >= 0x000700
        setDuration(startFade + ti->loop_length);
        gme_set_fade(m_emu, startFade, ti->loop_length);
#else
        setDuration(startFade + 8000);
        gme_set_fade(m_emu, startFade);
#endif
    }

    gme_free_info(ti);
}

void gmeBackend::checkRetCode(const char* error)
{
    if (error)
    {
        gme_delete(m_emu);
        throw loadError(QString("Error: %1").arg(error));
    }
}

bool gmeBackend::rewind()
{
    gme_seek_samples(m_emu, 0);
    return true;
}

bool gmeBackend::subtune(unsigned int i)
{
    if ((i > 0) && (i <= (unsigned int)gme_track_count(m_emu)))
    {
        m_currentTrack = i - 1;
        const char* error = gme_start_track(m_emu, m_currentTrack);
        if (error)
        {
            qWarning() << error;
            return false;
        }

        getInfo();
        return true;
    }

    qWarning() << "Invalid subtune" << i;
    return false;
}

void gmeBackend::openAsma(const QString& asmaPath)
{
#ifdef HAVE_STILVIEW
    if (asmaPath.isEmpty())
        return;

    m_stil = new STIL(ASMA_STIL, ASMA_BUGLIST);

    if (!m_stil->setBaseDir(asmaPath.toLocal8Bit().constData()))
    {
        qWarning() << m_stil->getErrorStr();
        utils::delPtr(m_stil);
    }
#endif
}

/*****************************************************************/

gmeConfig& gmeConfig::instance()
{
    static gmeConfig cfg(gmeBackend::name);
    return cfg;
}

#include "iconFactory.h"

#define GMESETTINGS gmeConfig::instance().m_settings

gmeConfigFrame::gmeConfigFrame(QWidget* win) :
    configFrame(win, CREDITS, LINK)
{
    matrix()->addWidget(new QLabel(tr("Samplerate"), this), 0, 0);
    QComboBox *freqBox = new QComboBox(this);
    matrix()->addWidget(freqBox, 0, 1);
    {
        QStringList items;
        items << "11025" << "22050" << "44100" << "48000";
        freqBox->addItems(items);
        freqBox->setMaxVisibleItems(items.size());
    }

    int val;
    switch (GMESETTINGS.samplerate)
    {
    case 11025:
        val = 0;
        break;
    case 22050:
        val = 1;
        break;
    default:
    case 44100:
        val = 2;
        break;
    case 48000:
        val = 3;
        break;
    }
    freqBox->setCurrentIndex(val);
    connect(freqBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
        [this](int val) {
            switch (val)
            {
            case 0:
                GMESETTINGS.samplerate = 11025;
                break;
            case 1:
                GMESETTINGS.samplerate = 22050;
                break;
            case 2:
                GMESETTINGS.samplerate = 44100;
                break;
            case 3:
                GMESETTINGS.samplerate = 48000;
                break;
            }
        }
    );

#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    QRegularExpression regex("^(?!UTF)", QRegularExpression::CaseInsensitiveOption);
    QStringList  codecs = QStringConverter::availableCodecs().filter(regex);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QStringList codecs;
    codecs << "ISO-8859-1";
#else
    QList<QByteArray> c = QTextCodec::availableCodecs();
    QStringList codecs;
    for (const QByteArray &item: c) {
        QString s = QString::fromLatin1(item);
        if (!s.startsWith("UTF", Qt::CaseInsensitive))
            codecs.append(s);
    }
#endif
    codecs.sort(Qt::CaseInsensitive);
    matrix()->addWidget(new QLabel(tr("String encoding"), this), 1, 0);
    QComboBox *encodings = new QComboBox(this);
    encodings->addItems(codecs);
    encodings->setMaxVisibleItems(5);
    matrix()->addWidget(encodings, 1, 1);

    encodings->setCurrentText(GMESETTINGS.encoding);
    connect(encodings, &QComboBox::currentTextChanged,
        [](const QString &text) {
            GMESETTINGS.encoding = text;
        }
    );

    {
        QGroupBox *group = new QGroupBox(tr("Equalizer"));
        QVBoxLayout *equalizerBox = new QVBoxLayout(group);
        group->setCheckable(true);
        group->setToolTip(tr("Enable equalizer"));
        group->setChecked(GMESETTINGS.equalizer);
        connect(group, &QGroupBox::toggled,
            [](bool val) {
                GMESETTINGS.equalizer = val;
            }
        );

        QGridLayout* mat = new QGridLayout();
        equalizerBox->addLayout(mat);
        mat->addWidget(new QLabel("Treble DB", this), 0, 0, 1, 1, Qt::AlignCenter);
        mat->addWidget(new QLabel("Bass frequency", this), 0, 1, 1, 1, Qt::AlignCenter);

        QDial *knob = new QDial(this);
        knob->setRange(-50, 5);
        //knob->setTickDelta(100);
        knob->setValue(GMESETTINGS.treble_dB);
        mat->addWidget(knob, 1, 0, 1, 1, Qt::AlignCenter);
        QLabel *tf = new QLabel(this);
        tf->setFrameStyle(QFrame::Panel|QFrame::Sunken);
        tf->setAlignment(Qt::AlignCenter);
        tf->setNum(GMESETTINGS.treble_dB);
        mat->addWidget(tf, 2, 0);
        knob->setMaximumSize(tf->height(), tf->height());
        connect(knob, &QDial::valueChanged,
            [tf](int val) {
                GMESETTINGS.treble_dB = val;
                tf->setNum(val);
            }
        );

        knob = new QDial(this);
        knob->setRange(1, 16000);
        //knob->setTickDelta(500);
        knob->setValue(GMESETTINGS.bass_freq);
        mat->addWidget(knob, 1, 1, 1, 1, Qt::AlignCenter);
        tf = new QLabel(this);
        tf->setFrameStyle(QFrame::Panel|QFrame::Sunken);
        tf->setAlignment(Qt::AlignCenter);
        tf->setNum(GMESETTINGS.bass_freq);
        mat->addWidget(tf, 2, 1);
        knob->setMaximumSize(tf->height(), tf->height());
        connect(knob, &QDial::valueChanged,
            [tf](int val) {
                GMESETTINGS.bass_freq = val;
                tf->setNum(val);
            }
        );

        matrix()->addWidget(group);
    }

    QHBoxLayout *hf = new QHBoxLayout();
    extraBottom()->addLayout(hf);

    hf->addWidget(new QLabel(tr("ASMA path:"), this));
    QLineEdit *asmaPath = new QLineEdit(this);
    asmaPath->setText(GMESETTINGS.asmaPath);
    hf->addWidget(asmaPath);
    connect(asmaPath, &QLineEdit::editingFinished,
        [asmaPath, this]() {
            QString path = asmaPath->text();
            if (!path.isEmpty() && !QFileInfo(path).exists())
            {
                QMessageBox::warning(this, tr("Warning"), tr("Path does not exists"));
            }
            else
            {
                GMESETTINGS.asmaPath = path;
            }
        }
    );
    QPushButton* button = new QPushButton(GET_ICON(icon_documentopen), tr("&Browse"), this);
    button->setToolTip(tr("Select ASMA directory"));
    hf->addWidget(button);
    connect(button, &QPushButton::clicked,
        [asmaPath, this]() {
            QString dir = QFileDialog::getExistingDirectory(this, tr("Select ASMA directory"), GMESETTINGS.asmaPath);
            if (!dir.isNull())
                GMESETTINGS.asmaPath = dir;

            asmaPath->setText(GMESETTINGS.asmaPath);
        }
    );
#ifndef HAVE_STILVIEW
     asmaPath->setEnabled(false);
     button->setEnabled(false);
#endif
     
}
