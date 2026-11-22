#include "native_typing.h"
#include "native_typing_reference_cases.h"
#include "typing_indicator.h"
#include "desktop_animation_policy.h"
#include "design_tokens.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFontDatabase>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace telegram_like::client::app_desktop;

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("TelegramLikeTypingComponentTests");
    QCoreApplication::setApplicationName("isolated");
    QTemporaryDir settingsDirectory;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settingsDirectory.path());
    qApp->setProperty("nativeBatterySavingOverride",false);
    const auto require = [](bool value, const char* message) {
        if (!value) throw std::runtime_error(message);
    };
    try {
        require(QString::fromLatin1(QT_VERSION_STR) == typing_reference::kQtVersion
            && QString::fromLatin1(qVersion()) == typing_reference::kQtVersion, "reference Qt version differs");
        require(kNativeTypingWidth == typing_reference::kWidth, "original animation width differs");
        const auto originalTheme=design::active_theme_variant();
        for(int theme=0;theme!=4;++theme) {
            const auto variant=static_cast<design::ThemeVariant>(theme);
            design::set_active_theme(variant);
            require(QColor(design::native_settings_colors().active_text)==QColor(typing_reference::kHeaderColors[theme]),"source header typing color differs");
            for(int role=0;role!=3;++role)
                require(design::native_dialog_typing_color(role==2,role==1,variant)==QColor(typing_reference::kDialogColors[theme][role]),"source sidebar typing color differs");
        }
        design::set_active_theme(originalTheme);
        for (const auto& test : typing_reference::kCases) {
            QImage image(qRound(26*test.dpr), qRound(20*test.dpr), QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(test.dpr);
            image.fill(Qt::transparent);
            const auto frame = native_typing_frame_time(10000+test.elapsed, 10000, test.disabled);
            { QPainter painter(&image); paint_native_typing_dots(painter, QPoint(1,14), frame, QColor(test.ink)); }
            const auto bytes = QByteArrayView(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes());
            const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
            if (hash != test.sha256) {
                std::cerr << "reference frame mismatch: time=" << test.elapsed << " dpr=" << test.dpr
                    << " disabled=" << test.disabled << " ink=" << test.ink << '\n';
                throw std::runtime_error("original typing raster differs");
            }
        }
        const auto dots = native_typing_dots(QPointF(1,14), 0);
        require(dots[0].center == QPointF(5.5,9.5) && dots[1].center.x()-dots[0].center.x()==6
            && std::abs(dots[0].radius-16./12.)<1e-12, "source dot position/spacing/small radius differs");
        require(std::abs(native_typing_dots({},320)[0].radius-28./12.)<1e-12, "source large radius differs");
        require(native_typing_frame_time(9000,10000,false)==0 && native_typing_frame_time(10800,10000,false)==0
            && native_typing_frame_time(10640,10000,true)==0, "source clock clamp/period/disabled frame differs");

        const NativeTypingScope scope{1,3,"account-A","self"};
        NativeTypingState state;
        require(state.setScope(scope) && state.empty(), "initial typing scope missing");
        require(!state.applyPulse(scope,"g","self",true,0) && !state.applyPulse(scope,"g",{},true,0)
            && !state.applyPulse(scope,{},"bob",true,0), "self or malformed action accepted");
        require(state.applyPulse(scope,"g","bob",true,0) && state.nextExpiry()==6000, "source six-second expiry missing");
        state.applyPulse(scope,"g","carol",true,1500);
        require(state.users("g")==QStringList({"bob","carol"}) && state.startedAt("g")==0, "group membership/origin lost");
        state.applyPulse(scope,"g","bob",true,5000);
        require(state.users("g")==QStringList({"bob","carol"}) && state.nextExpiry()==7500, "repeat duplicated/reordered another typer");
        require(!state.removeExpired(7499) && state.removeExpired(7500)
            && state.users("g")==QStringList({"bob"}) && state.nextExpiry()==11000, "per-user expiry erased a refreshed user");
        require(!state.applyPulse(scope,"g","unknown",false,8000) && state.users("g").size()==1, "unknown Stop cleared another user");
        state.applyPulse(scope,"other","dana",true,8000);
        require(state.applyPulse(scope,"g","bob",false,8000) && state.users("g").isEmpty()
            && state.users("other")==QStringList({"dana"}), "Stop crossed peer boundary");
        require(!state.removeExpired(13999) && state.removeExpired(14000) && state.empty() && !state.nextExpiry(), "last expiry retained stale action");
        state.applyPulse(scope,"g","bob",true,15000);
        require(state.startedAt("g")==15000 && !state.setScope(scope) && state.users("g").size()==1, "same scope reset live action");
        for (int field=0; field!=4; ++field) {
            NativeTypingState isolated;
            isolated.setScope(scope); isolated.applyPulse(scope,"g","bob",true,0);
            auto changed=scope;
            if(field==0) ++changed.provider;
            if(field==1) ++changed.generation;
            if(field==2) changed.account="account-B";
            if(field==3) changed.user="another-self";
            require(isolated.setScope(changed) && isolated.empty(), "scope transition retained old typing");
            require(!isolated.applyPulse(scope,"g","bob",true,1000) && isolated.empty(), "old actor action revived after scope transition");
            require(isolated.applyPulse(changed,"g","carol",true,1000), "current scope action rejected");
        }
        require(native_typing_label(true,{"Never expose protocol IDs"})=="typing", "direct user label differs");
        require(native_typing_label(false,{"Blake"})=="Blake is typing"
            && native_typing_label(false,{"Blake","Alex"})=="Blake and Alex are typing"
            && native_typing_label(false,{"Blake","Alex","Casey"})=="3 people are typing", "native group labels differ");
        require(native_typing_label(false,{}) .isEmpty() && native_typing_label(false,{""})=="typing"
            && native_typing_label(false,{"Blake",""})=="2 people are typing", "missing metadata invented a name");
        require(native_typing_label(false,{"Alex & <Team>"})=="Alex & <Team> is typing", "display metadata was rewritten");
        require(settingsDirectory.isValid(),"isolated widget settings missing");
        const auto fontPath=argc>1 ? QString::fromLocal8Bit(argv[1])
            : QStringLiteral("client/src/app_desktop/assets/application/controls/fonts/OpenSans-Regular.ttf");
        require(QFontDatabase::addApplicationFont(fontPath)>=0,"original Open Sans fixture unavailable");
        native_animation_set_preview(true);
        const auto wait=[](const std::function<bool()>& ready) { if(ready()) return true; QEventLoop loop; QTimer poll,deadline; poll.setInterval(1); deadline.setSingleShot(true); QObject::connect(&poll,&QTimer::timeout,&loop,[&] { if(ready()) loop.quit(); }); QObject::connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit); poll.start(); deadline.start(5000); loop.exec(); return ready(); };
        QWidget window; window.resize(220,40); window.show();
        TypingIndicator indicator(&window); indicator.setGeometry(0,0,200,24);
        const auto origin=native_typing_now()-200;
        indicator.setTypingText("Blake and Alex are typing",origin);
        auto* timer=indicator.findChild<QTimer*>("typingAnimationTimer");
        require(indicator.active() && indicator.text()=="Blake and Alex are typing" && indicator.startedAt()==origin,
            "widget lost shared action label/origin");
        require(indicator.font().family()=="Open Sans" && indicator.font().pixelSize()==13
            && indicator.minimumSizeHint().width()==0 && indicator.sizeHint().width()>40,"native font/elision hints differ");
        require(timer && timer->interval()==16 && wait([&] { return timer->isActive(); }),"visible typing repaint clock missing");
        QSettings().setValue("preview/power/interface",false); native_animation_reload();
        require(!timer->isActive() && indicator.animationFrame()==0 && indicator.active(),"power saver changed membership or left motion active");
        indicator.resize(40,24); const auto narrow=indicator.grab();
        require(!narrow.isNull() && narrow.width()==qRound(40*narrow.devicePixelRatio()),"narrow widget expands to full label");
        QSettings().setValue("preview/power/interface",true); native_animation_reload();
        require(wait([&] { return timer->isActive(); }) && indicator.startedAt()==origin,"resume restarted original action clock");
        indicator.hide(); require(wait([&] { return !timer->isActive(); }),"hidden typing kept cosmetic clock");
        indicator.show(); require(wait([&] { return timer->isActive(); }),"shown typing failed to resume");
        indicator.setTypingText({}); require(!indicator.active() && !indicator.isVisible() && !timer->isActive(),"empty action retained widget/timer");
        std::cout << "[qt-version] compile=" << QT_VERSION_STR << " runtime=" << qVersion() << '\n';
        std::cout << "Original typing rasters: " << typing_reference::kCases.size()
            << ";source lifetime/group/independent Stop/refresh/peer/scope/actor/unknown metadata;actual widget font/elision/shared clock/power/hide/resume passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
