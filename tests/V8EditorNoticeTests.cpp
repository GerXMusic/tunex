// V8 (D-408): los problemas del analisis son estado del editor, no dialogos.
//
// Criterio escrito antes de medir:
// - Un solo canal (`EditorController::takeEditorNotice`) entrega un aviso por
//   publicacion: kind, resumen de una linea y el detalle completo que llevaba el
//   modal. Sin publicacion pendiente, take() dice que no.
// - Dos problemas sin recoger se funden en el ultimo (el timer pinta lo vigente,
//   no una cola de ventanas).
// - El aviso de "ya no hay problema" es Clear y no es un problema.
// - El camino real de analisis publica UN aviso de la familia del analisis
//   (runtime ONNX, modelo ausente, modelo que no carga, inferencia vacia o
//   vocoder), con texto accionable, y NO abre ninguna ventana: despues de
//   drenar el message loop no hay componente modal ni DialogWindow.
//
// Que la maquina tenga los modelos instalados decide CUAL de esos avisos sale,
// no si sale: la prueba no se ata a los ficheros de esta maquina. Que el camino
// no pueda volver a presentar con AlertWindow lo fija ademas el SourceGuard
// `editor-notices` sobre Source/Audio.

#include "../Source/Audio/EditorController.h"
#include "../Source/Audio/EditorNotice.h"
#include "../Source/Models/Project.h"
#include "../Source/UI/Main/EditorNoticePaint.h"
#include "TestAssert.h"

#include <iostream>

namespace {

bool anyDialogOnDesktop()
{
    const auto &desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i)
        if (dynamic_cast<juce::DialogWindow*>(desktop.getComponent(i)) != nullptr)
            return true;
    return false;
}

void drainMessages()
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil(60);
}

bool isAnalysisProblem(EditorNotice::Kind kind)
{
    switch (kind)
    {
    case EditorNotice::Kind::RuntimeUnavailable:
    case EditorNotice::Kind::ModelMissing:
    case EditorNotice::Kind::ModelLoadFailed:
    case EditorNotice::Kind::InferenceFailed:
    case EditorNotice::Kind::VocoderLoadFailed:
        return true;
    default:
        return false;
    }
}

// Same as the internal call sites: build the notice and publish it through the
// one public entry point.
void publish(EditorController& controller, EditorNotice::Kind kind,
             const juce::String& summary, const juce::String& detail)
{
    EditorNotice notice;
    notice.kind = kind;
    notice.summary = summary;
    notice.detail = detail;
    controller.publishEditorNotice(notice);
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    // 1. El canal: una publicacion = un aviso; el ultimo gana; Clear limpia.
    {
        EditorController controller(false);

        EditorNotice none;
        CHECK(!controller.takeEditorNotice(none));

        const juce::String summary = "Falta el archivo del modelo";
        const juce::String detail = "fcpe.onnx no esta en\nC:\\models";
        publish(controller, EditorNotice::Kind::ModelMissing, summary, detail);

        EditorNotice got;
        CHECK(controller.takeEditorNotice(got));
        CHECK(got.kind == EditorNotice::Kind::ModelMissing);
        CHECK(got.isProblem());
        CHECK(!got.isClear());
        CHECK(got.summary == summary);
        CHECK(got.detail == detail);
        CHECK(!controller.takeEditorNotice(got)); // un aviso por publicacion

        // Dos problemas sin recoger: se funden en el ultimo.
        publish(controller, EditorNotice::Kind::InferenceFailed, "A", "a");
        publish(controller, EditorNotice::Kind::VocoderLoadFailed, "B", "b");
        EditorNotice last;
        CHECK(controller.takeEditorNotice(last));
        CHECK(last.kind == EditorNotice::Kind::VocoderLoadFailed);
        CHECK(last.summary == "B");
        CHECK(last.detail == "b");
        CHECK(!controller.takeEditorNotice(last));

        // "Ya no hay problema" no es un problema.
        publish(controller, EditorNotice::Kind::Clear, {}, {});
        EditorNotice cleared;
        CHECK(controller.takeEditorNotice(cleared));
        CHECK(cleared.isClear());
        CHECK(!cleared.isProblem());
        CHECK(!controller.takeEditorNotice(cleared));

        // Un problema sin titular toma la primera linea del detalle.
        publish(controller, EditorNotice::Kind::RuntimeUnavailable, {},
                "primera linea\ndetalle");
        EditorNotice derived;
        CHECK(controller.takeEditorNotice(derived));
        CHECK(derived.summary == "primera linea");
        CHECK(derived.detail.contains("detalle"));

        drainMessages();
        CHECK(juce::Component::getNumCurrentlyModalComponents() == 0);
        CHECK(!anyDialogOnDesktop());
    }

    // 2. Lo que el timer hace con el aviso: pintarlo o limpiar solo lo suyo.
    {
        EditorNotice problem;
        problem.kind = EditorNotice::Kind::ModelLoadFailed;
        problem.summary = "Model load failed";
        problem.detail = "fcpe.onnx /ruta";

        auto update = editorNotices::railUpdateFor(problem, {}, "otro aviso");
        CHECK(update.touch);
        CHECK(!update.clear);
        CHECK(update.summary == problem.summary);
        CHECK(update.detail == problem.detail);
        CHECK(update.shownText == problem.summary);

        // "Ya no hay problema" borra el aviso que este canal pinto.
        EditorNotice clear;
        clear.kind = EditorNotice::Kind::Clear;
        update = editorNotices::railUpdateFor(clear, problem.summary,
                                              problem.summary);
        CHECK(update.touch);
        CHECK(update.clear);
        CHECK(update.shownText.isEmpty());

        // Y no borra uno ajeno.
        update = editorNotices::railUpdateFor(clear, problem.summary,
                                              "aviso de motor");
        CHECK(!update.touch);
        update = editorNotices::railUpdateFor(clear, {}, "aviso de motor");
        CHECK(!update.touch);

        // Sin aviso no se toca nada.
        EditorNotice none;
        update = editorNotices::railUpdateFor(none, {}, {});
        CHECK(!update.touch);
        CHECK(!update.clear);
    }

    // 3. El camino real de analisis publica el aviso y no abre ventanas.
    {
        EditorController controller(false);

        Project project;
        auto &audio = project.getAudioData();
        audio.sampleRate = 44100.0;
        audio.waveform.setSize(1, 4410);
        audio.waveform.clear();

        // Que la maquina tenga o no los modelos instalados decide CUAL de los
        // avisos del analisis sale (runtime, modelo ausente, modelo que no
        // carga); lo que no depende de la maquina -y es lo que se comprueba- es
        // que sale por el canal, con texto accionable, y que no abre ventana.
        controller.analyzeAudio(project, [](double, const juce::String &) {},
                                nullptr);
        drainMessages();

        EditorNotice notice;
        CHECK(controller.takeEditorNotice(notice));
        CHECK(notice.isProblem());
        CHECK(notice.summary.isNotEmpty());
        CHECK(notice.detail.isNotEmpty());
        CHECK(isAnalysisProblem(notice.kind));
        // El detalle conserva lo que llevaba el modal: nombre de fichero o
        // ruta. No se exige uno concreto para no atar la prueba a esta maquina.
        CHECK(notice.detail.contains("fcpe.onnx") ||
              notice.detail.contains("rmvpe.onnx") ||
              notice.detail.contains("cent_table.bin") ||
              notice.detail.contains("mel_filterbank.bin") ||
              notice.detail.contains("onnxruntime") ||
              notice.detail.contains("ONNX"));
        std::cout << "analysis notice kind=" << static_cast<int>(notice.kind)
                  << " summary=" << notice.summary << "\n";

        drainMessages();
        CHECK(juce::Component::getNumCurrentlyModalComponents() == 0);
        CHECK(!anyDialogOnDesktop());
    }

    std::cout << "V8EditorNoticeTests passed\n";
    return 0;
}
