#include "app_desktop/exports/native_export_panel.h"
#include "app_desktop/desktop_widgets.h"
#include "downloads/download_preferences.h"
#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QDir>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSlider>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <array>
#include <vector>
#include <algorithm>
#include <stdexcept>
namespace telegram_like::client::app_desktop {
namespace {
namespace model=telegram_like::client::exports;
class ExportSizeSlider final:public QSlider {
 NativeExportPanel::ColorResolver color_;
 void point(int x){setValue(QStyle::sliderValueFromPosition(minimum(),maximum(),std::clamp(x-7,0,std::max(1,width()-15)),std::max(1,width()-15),layoutDirection()==Qt::RightToLeft));}
public:
 ExportSizeSlider(NativeExportPanel::ColorResolver color,QWidget* parent):QSlider(Qt::Horizontal,parent),color_(std::move(color)){setRange(0,99);setPageStep(10);setSingleStep(1);setFixedHeight(23);setFocusPolicy(Qt::StrongFocus);setAccessibleName("Media size limit");}
protected:
 void paintEvent(QPaintEvent*)override{QPainter p(this);p.setRenderHint(QPainter::Antialiasing);const auto position=QStyle::sliderPositionFromValue(minimum(),maximum(),value(),std::max(1,width()-15),layoutDirection()==Qt::RightToLeft)+7;const auto fg=color_("windowActiveTextFg",QColor("#168acd"));p.setPen(QPen(color_("mediaPlayerInactiveFg",QColor("#d2e3ed")),3,Qt::SolidLine,Qt::RoundCap));p.drawLine(7,height()/2,width()-8,height()/2);p.setPen(QPen(fg,3,Qt::SolidLine,Qt::RoundCap));p.drawLine(layoutDirection()==Qt::RightToLeft?width()-8:7,height()/2,position,height()/2);p.setPen(Qt::NoPen);p.setBrush(fg);p.drawEllipse(QPointF(position,height()/2),7.5,7.5);if(hasFocus()){auto focus=fg;focus.setAlpha(35);p.setBrush(focus);p.drawEllipse(QPointF(position,height()/2),11.,11.);}}
 void mousePressEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton){setSliderDown(true);point(qRound(e->position().x()));setFocus(Qt::MouseFocusReason);e->accept();}else QSlider::mousePressEvent(e);}
 void mouseMoveEvent(QMouseEvent* e)override{if(e->buttons()&Qt::LeftButton){point(qRound(e->position().x()));e->accept();}else QSlider::mouseMoveEvent(e);}
 void mouseReleaseEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton){point(qRound(e->position().x()));setSliderDown(false);e->accept();}else QSlider::mouseReleaseEvent(e);}
};
}
struct NativeExportPanel::Impl {
 NativeExportPanel* owner;ColorResolver color;model::ExportOptions draft;QString directory;
 struct Choice {model::Mask mask;NativeCheckBox* button;};
 std::vector<Choice> data,media,onlyMy;std::array<NativeRadioButton*,3> formats{};
 QWidget *header,*body,*mediaGroup;QLabel *title,*location,*sizeLabel,*error;QScrollArea* scroll;ExportSizeSlider* slider;QAbstractButton *start,*cancel;
 bool updating=false,styling=false,waiting=false,dragging=false;quint64 pickerSerial=0;QPoint dragOrigin,windowOrigin;
 bool current(){if(!owner->isVisible())return false;if(owner->valid&&!owner->valid()){owner->reject();return false;}return true;}
 QWidget* row(QVBoxLayout* layout,int left=22,int top=8,int bottom=8){auto* result=new QWidget;auto* box=new QHBoxLayout(result);box->setContentsMargins(left,top,22,bottom);box->setSpacing(0);layout->addWidget(result);return result;}
 void section(QVBoxLayout* layout,QString text,const char* name){auto* wrap=row(layout,22,20,9);auto* label=new QLabel(std::move(text),wrap);label->setObjectName(name);label->setProperty("exportSection",true);label->setTextFormat(Qt::PlainText);QFont font("Open Sans");font.setPixelSize(15);font.setWeight(QFont::DemiBold);label->setFont(font);static_cast<QHBoxLayout*>(wrap->layout())->addWidget(label);}
 void about(QVBoxLayout* layout,QString text){auto* wrap=row(layout,22,0,16);auto* label=new QLabel(std::move(text),wrap);label->setProperty("exportAbout",true);label->setTextFormat(Qt::PlainText);label->setWordWrap(true);QFont font("Open Sans");font.setPixelSize(13);label->setFont(font);static_cast<QHBoxLayout*>(wrap->layout())->addWidget(label);}
 NativeCheckBox* option(QVBoxLayout* layout,QString text,model::Mask mask,bool isMedia=false){auto* wrap=row(layout);auto* button=new NativeCheckBox(std::move(text),wrap);button->setObjectName(QString(isMedia?"exportMedia_":"exportData_")+QString::number(mask));button->setProperty(isMedia?"exportMediaMask":"exportDataMask",mask);static_cast<QHBoxLayout*>(wrap->layout())->addWidget(button);(isMedia?media:data).push_back({mask,button});QObject::connect(button,&QCheckBox::toggled,owner,[this,mask,isMedia](bool checked){if(updating||!current())return;auto& flags=isMedia?draft.media_types:draft.types;if(checked)flags|=mask;else flags&=~mask;refresh();notify();});return button;}
 void chat(QVBoxLayout* layout,QString text,model::Mask mask){option(layout,std::move(text),mask);auto* wrap=row(layout,56,4,12);auto* button=new NativeCheckBox("Only my messages",wrap);button->setObjectName("exportOnlyMy_"+QString::number(mask));button->setProperty("exportOnlyMyMask",mask);static_cast<QHBoxLayout*>(wrap->layout())->addWidget(button);onlyMy.push_back({mask,button});QObject::connect(button,&QCheckBox::toggled,owner,[this,mask](bool checked){if(updating||!current())return;if(mask&model::data::never_full){refresh();return;}if(checked)draft.full_chats&=~mask;else draft.full_chats|=mask;refresh();notify();});}
 void notify(){if(!updating&&model::valid_options(draft)){const auto callback=owner->changed;if(callback)callback();}}
 void refresh(){QScopedValueRollback guard(updating,true);for(const auto& choice:data)choice.button->setChecked((draft.types&choice.mask)==choice.mask);for(const auto& choice:media)choice.button->setChecked((draft.media_types&choice.mask)==choice.mask);for(const auto& choice:onlyMy){choice.button->setChecked((draft.full_chats&choice.mask)!=choice.mask);choice.button->setEnabled(!(choice.mask&model::data::never_full));choice.button->parentWidget()->setVisible(bool(draft.types&choice.mask));}mediaGroup->setVisible(model::media_visible(draft));for(int i=0;i<3;++i)formats[i]->setChecked(int(draft.format)==i);slider->setValue(model::nearest_size_index(draft.media_size_limit));sizeLabel->setText("Size limit: "+QString::number(draft.media_size_limit/model::mebibyte)+" MB");start->setVisible(model::can_start(draft));start->setEnabled(!waiting);location->setEnabled(!waiting);owner->setProperty("exportFolderWaiting",waiting);owner->setProperty("exportMediaVisible",model::media_visible(draft));refreshPath();body->updateGeometry();}
 void refreshPath(){const auto raw=QDir::toNativeSeparators(directory);location->setToolTip(raw);const QString prefix="Download path: ";const auto available=std::max(1,owner->width()-44-QFontMetrics(location->font()).horizontalAdvance(prefix));const auto visible=QFontMetrics(location->font()).elidedText(raw.isEmpty()?QString("Choose folder"):raw,Qt::ElideMiddle,available);location->setText(prefix+QString("<a href=\"choose\" style=\"color:%1;text-decoration:none\">%2</a>").arg(color("windowActiveTextFg",QColor("#168acd")).name(),visible.toHtmlEscaped()));}
 void choose(){if(!current()||waiting)return;const auto picker=owner->chooseDirectory;if(!picker){owner->setError("Folder selection is unavailable right now.");return;}waiting=true;refresh();const auto serial=++pickerSerial;const QPointer<NativeExportPanel> life(owner);picker(directory,[life,serial](QString selected){if(!life)return;auto& s=*life->impl_;if(serial!=s.pickerSerial||!s.current())return;s.waiting=false;if(!selected.isEmpty()){if(selected.contains(QChar(0))){s.owner->setError("Choose a valid folder.");s.refresh();return;}const auto normalized=downloads::normalized_custom_directory(std::move(selected));if(normalized.isEmpty()){s.owner->setError("Choose a valid folder.");s.refresh();return;}s.directory=normalized;s.error->hide();s.refresh();s.notify();}else s.refresh();});}
 void style(){if(styling)return;QScopedValueRollback guard(styling,true);const auto bg=color("boxBg",Qt::white),fg=color("boxTextFg",QColor("#222222")),muted=color("windowSubTextFg",QColor("#999999"));owner->setStyleSheet(QString("QDialog#nativeExportModal{background:%1;border:0;border-radius:8px;} QWidget#exportSettingsBody{background:%1;} QScrollArea#exportSettingsScroll{border:0;background:%1;} QLabel{background:transparent;color:%2;} QLabel[exportAbout=\"true\"]{color:%3;} QLabel#exportSettingsError{color:%4;padding:8px 22px;} QScrollBar:vertical{width:6px;background:transparent;} QScrollBar::handle:vertical{background:%5;min-height:24px;border-radius:3px;} QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}").arg(bg.name(),fg.name(),muted.name(),color("boxTextFgError",QColor("#d44b45")).name(),color("scrollBarBg",QColor("#cccccc")).name(QColor::HexArgb)));refreshPath();slider->update();}
 Impl(NativeExportPanel* o,HeaderFactory makeClose,ButtonFactory makeButton,ColorResolver resolver):owner(o),color(std::move(resolver)){
  if(!makeClose||!makeButton||!color)throw std::invalid_argument("Export panel needs native controls and theme");
  owner->setObjectName("nativeExportModal");owner->setWindowTitle("Export Your Data");owner->setAttribute(Qt::WA_DeleteOnClose);owner->setWindowModality(Qt::NonModal);owner->setWindowIcon(qApp->windowIcon());owner->setFixedWidth(364);owner->resize(364,528);owner->setMinimumHeight(300);
  auto* outer=new QVBoxLayout(owner);outer->setContentsMargins(0,0,0,0);outer->setSpacing(0);header=new QWidget(owner);header->setObjectName("exportSettingsHeader");header->setFixedHeight(48);auto* top=new QHBoxLayout(header);top->setContentsMargins(22,0,0,0);top->setSpacing(0);title=new QLabel("Export Your Data",header);title->setTextFormat(Qt::PlainText);QFont titleFont("Open Sans");titleFont.setPixelSize(16);titleFont.setWeight(QFont::DemiBold);title->setFont(titleFont);top->addWidget(title,1);auto* close=makeClose(header);if(!close)throw std::invalid_argument("Export header factory returned null");close->setObjectName("exportSettingsClose");close->setAccessibleName("Close");close->setFixedSize(48,48);top->addWidget(close);QObject::connect(close,&QAbstractButton::clicked,owner,&QDialog::reject);outer->addWidget(header);header->installEventFilter(owner);title->installEventFilter(owner);
  error=new QLabel(owner);error->setObjectName("exportSettingsError");error->setTextFormat(Qt::PlainText);error->setWordWrap(true);error->hide();outer->addWidget(error);
  scroll=new QScrollArea(owner);scroll->setObjectName("exportSettingsScroll");scroll->setWidgetResizable(true);scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);scroll->setFrameShape(QFrame::NoFrame);body=new QWidget;body->setObjectName("exportSettingsBody");auto* layout=new QVBoxLayout(body);layout->setContentsMargins(0,0,0,8);layout->setSpacing(0);scroll->setWidget(body);outer->addWidget(scroll,1);
  option(layout,"Account information",model::data::personal_info|model::data::userpics);about(layout,"Your chosen display name, username, phone number and profile photos.");
  option(layout,"Contacts list",model::data::contacts);about(layout,"If you allow access, contacts are continuously synced with Telegram. You can adjust this in Settings > Privacy & Security on mobile devices.");
  option(layout,"Story archive",model::data::stories);about(layout,"All stories you posted from Telegram mobile apps.");
  option(layout,"Music on Profiles",model::data::profile_music);about(layout,"All tracks you saved to your playlist.");
  section(layout,"Chat export settings","exportChatsSection");option(layout,"Personal chats",model::data::personal_chats);option(layout,"Bot chats",model::data::bot_chats);chat(layout,"Private groups",model::data::private_groups);chat(layout,"Private channels",model::data::private_channels);chat(layout,"Public groups",model::data::public_groups);chat(layout,"Public channels",model::data::public_channels);
  mediaGroup=new QWidget(body);mediaGroup->setObjectName("exportMediaGroup");auto* mediaLayout=new QVBoxLayout(mediaGroup);mediaLayout->setContentsMargins(0,0,0,0);mediaLayout->setSpacing(0);layout->addWidget(mediaGroup);section(mediaLayout,"Media export settings","exportMediaSection");
  option(mediaLayout,"Photos",model::media::photo,true);option(mediaLayout,"Videos",model::media::video,true);option(mediaLayout,"Voice messages",model::media::voice,true);option(mediaLayout,"Video messages",model::media::video_message,true);option(mediaLayout,"Stickers",model::media::sticker,true);option(mediaLayout,"GIFs",model::media::gif,true);auto* files=option(mediaLayout,"Files",model::media::file,true);sizeLabel=new QLabel(files->parentWidget());sizeLabel->setObjectName("exportSizeLabel");QFont font("Open Sans");font.setPixelSize(13);sizeLabel->setFont(font);static_cast<QHBoxLayout*>(files->parentWidget()->layout())->addWidget(sizeLabel,0,Qt::AlignRight);
  auto* sizeRow=row(mediaLayout);slider=new ExportSizeSlider(color,sizeRow);slider->setObjectName("exportSizeSlider");static_cast<QHBoxLayout*>(sizeRow->layout())->addWidget(slider);QObject::connect(slider,&QSlider::valueChanged,owner,[this](int index){if(updating||!current())return;if(const auto size=model::size_limit_for_index(index)){draft.media_size_limit=*size;refresh();notify();}});
  section(layout,"Other","exportOtherSection");option(layout,"Active sessions",model::data::sessions);about(layout,"We may store this to display your connected devices in Settings > Privacy & Security > Show all sessions.");option(layout,"Miscellaneous data",model::data::other);about(layout,"Other types of data not mentioned above (beta).");
  section(layout,"Location and format","exportFormatSection");auto* pathRow=row(layout);location=new QLabel(pathRow);location->setObjectName("exportLocationLink");location->setTextFormat(Qt::RichText);location->setTextInteractionFlags(Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);location->setOpenExternalLinks(false);location->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);location->setFixedHeight(21);location->setFont(font);static_cast<QHBoxLayout*>(pathRow->layout())->addWidget(location);QObject::connect(location,&QLabel::linkActivated,owner,[this](const QString& link){if(link=="choose")choose();});
  auto* group=new QButtonGroup(owner);group->setExclusive(true);const std::array<QString,3> names={"Human-readable HTML","Machine-readable JSON","Both"};for(int i=0;i<3;++i){auto* wrap=row(layout);auto* button=new NativeRadioButton(names[i],wrap);formats[i]=button;button->setObjectName("exportFormat_"+QString::number(i));button->setProperty("exportFormat",i);group->addButton(button,i);static_cast<QHBoxLayout*>(wrap->layout())->addWidget(button);}QObject::connect(group,&QButtonGroup::idClicked,owner,[this](int index){if(updating||!current())return;draft.format=static_cast<model::Format>(index);refresh();notify();});
  auto* footer=new QWidget(owner);footer->setObjectName("exportSettingsFooter");auto* buttons=new QHBoxLayout(footer);buttons->setContentsMargins(6,10,10,10);buttons->setSpacing(0);buttons->addStretch();cancel=makeButton("Cancel",footer);start=makeButton("Export",footer);if(!cancel||!start)throw std::invalid_argument("Export footer factory returned null");cancel->setObjectName("exportSettingsCancel");start->setObjectName("exportSettingsStart");for(auto* button:{cancel,start}){button->setFixedHeight(34);buttons->addWidget(button);}outer->addWidget(footer);QObject::connect(cancel,&QAbstractButton::clicked,owner,&QDialog::reject);QObject::connect(start,&QAbstractButton::clicked,owner,[this]{if(!current()||waiting||!model::can_start(draft))return;const auto callback=owner->requestExport;if(callback)callback(draft,directory);});
  auto* guard=new QTimer(owner);guard->setInterval(100);QObject::connect(guard,&QTimer::timeout,owner,[this]{if(owner->isVisible()&&owner->valid&&!owner->valid())owner->reject();});guard->start();refresh();style();
 }
};
NativeExportPanel::NativeExportPanel(HeaderFactory header,ButtonFactory button,ColorResolver color,QWidget* parent):QDialog(parent,Qt::Window|Qt::FramelessWindowHint){impl_=std::make_unique<Impl>(this,std::move(header),std::move(button),std::move(color));}
NativeExportPanel::~NativeExportPanel()=default;
bool NativeExportPanel::setState(exports::ExportOptions value,QString directory){if(!exports::valid_options(value)||directory.contains(QChar(0)))return false;impl_->draft=value;impl_->directory=std::move(directory);impl_->refresh();return true;}
exports::ExportOptions NativeExportPanel::options()const{return impl_->draft;}
QString NativeExportPanel::directory()const{return impl_->directory;}
void NativeExportPanel::setError(QString error){impl_->error->setText(std::move(error));impl_->error->setVisible(!impl_->error->text().isEmpty());}
void NativeExportPanel::setRunning(bool running) {
    impl_->scroll->setEnabled(!running);
    impl_->start->setEnabled(!running);
    impl_->start->setText(running ? "Exporting…" : "Export");
}
bool NativeExportPanel::event(QEvent* event){const bool result=QDialog::event(event);if(impl_&&(event->type()==QEvent::StyleChange||event->type()==QEvent::PaletteChange))impl_->style();return result;}
bool NativeExportPanel::eventFilter(QObject* watched,QEvent* event){if(!impl_)return QDialog::eventFilter(watched,event);auto& s=*impl_;if(watched==s.header||watched==s.title){if(event->type()==QEvent::MouseButtonPress){auto* e=static_cast<QMouseEvent*>(event);if(e->button()==Qt::LeftButton){if(windowHandle()&&windowHandle()->startSystemMove())return true;s.dragging=true;s.dragOrigin=e->globalPosition().toPoint();s.windowOrigin=pos();return true;}}else if(event->type()==QEvent::MouseMove&&s.dragging){auto* e=static_cast<QMouseEvent*>(event);if(e->buttons()&Qt::LeftButton)move(s.windowOrigin+e->globalPosition().toPoint()-s.dragOrigin);return true;}else if(event->type()==QEvent::MouseButtonRelease)s.dragging=false;}return QDialog::eventFilter(watched,event);}
}
