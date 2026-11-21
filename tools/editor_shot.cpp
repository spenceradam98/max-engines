// Renders one engine's plugin editor to a PNG without a host: max_shot_<kind> out.png [preset] [width height]
#include <cstdlib>

#include "PluginProcessor.h"

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc < 2) return 2;
    MaxEngineProcessor p;
    p.prepareToPlay(48000, 512);
    if (argc > 2) p.loadPreset(std::atoi(argv[2]));
    std::unique_ptr<juce::AudioProcessorEditor> ed(p.createEditor());
    ed->setSize(argc > 4 ? std::atoi(argv[3]) : 1100, argc > 4 ? std::atoi(argv[4]) : 720);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
    const auto img = ed->createComponentSnapshot(ed->getLocalBounds(), true, 2.0f);
    juce::File out(juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]));
    out.deleteFile();
    juce::FileOutputStream os(out);
    return juce::PNGImageFormat().writeImageToStream(img, os) ? 0 : 1;
}
