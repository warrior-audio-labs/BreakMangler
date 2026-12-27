#include "plugin.hpp"
#include "Sample.hpp"
#include "ClipboardPath.hpp"
#include <osdialog.h>
#include <patch.hpp>
#include <vector>
#include <array>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <atomic>
#include <fstream>
#include <cstdint>
#include <cstdio>

// Standard module-menu shortcut fallback for keyboard/RackAccess users.
// RackAccess normally handles Command+Enter (Control+Enter on macOS); if its
// key hook is inactive or throws while building a menu, Rack's own key
// dispatch reaches the module widget and opens the same context menu.
static bool warriorIsModuleMenuKey(int key, int mods, int action) {
	if (action != GLFW_PRESS || (key != GLFW_KEY_ENTER && key != GLFW_KEY_KP_ENTER))
		return false;
	int m = mods & RACK_MOD_MASK;
	if (m == RACK_MOD_CTRL)
		return true;
#if defined ARCH_MAC
	if (m == GLFW_MOD_CONTROL)
		return true;
#endif
	return false;
}


static std::string bmBasename(const std::string& path) { std::size_t slash = path.find_last_of("/\\"); return (slash == std::string::npos) ? path : path.substr(slash + 1); }
static bool bmFileExists(const std::string& path) { return !path.empty() && system::isFile(path); }
static uint64_t bmFnv1a64(const std::string& s) { uint64_t h = 1469598103934665603ULL; for (unsigned char c : s) { h ^= (uint64_t)c; h *= 1099511628211ULL; } return h; }
static std::string bmShortHash(const std::string& s) { char buf[16]; std::snprintf(buf, sizeof(buf), "%06x", (unsigned)(bmFnv1a64(s)&0xFFFFFFULL)); return std::string(buf); }
static bool bmCopyFile(const std::string& src, const std::string& dst) {
	if (src.empty() || dst.empty() || src == dst) return false;
	std::ifstream in(src, std::ios::binary); if (!in) return false;
	std::ofstream out(dst, std::ios::binary | std::ios::trunc); if (!out) return false;
	char buf[32768]; while (in) { in.read(buf, sizeof(buf)); std::streamsize n = in.gcount(); if (n>0){ out.write(buf,n); if(!out) return false; } }
	out.flush(); return (bool)out;
}
static std::string bmPatchDir() { if (!APP || !APP->patch) return std::string(); std::string patchPath = APP->patch->path; if (patchPath.empty()) return std::string(); return system::getDirectory(patchPath); }

struct BreakMangler : Module {
	static constexpr int NUM_SLOTS = 8;
	static constexpr int MAX_SLICES = 64;
	static constexpr int MAX_STEPS = 64;
	static constexpr int NUM_BANKS = 4;
	static constexpr int NUM_PATTERNS = 8;

	struct SliceStep {
		int sliceIndex = 0;
		float pitch = 0.f;
		float volume = 1.f;
		bool reverse = false;
		int repeatCount = 1;
		float probability = 1.f;
		bool muted = false;
	};

	struct Pattern {
		std::vector<SliceStep> steps;
		std::string name = "Pattern";
		Pattern() { steps.resize(16); for (int i=0;i<16;i++) steps[i].sliceIndex=i%16; }
	};

	struct Bank { std::array<Pattern, NUM_PATTERNS> patterns; };

	struct Slot {
		std::shared_ptr<SampleBuffer> buffer; // loaded sample
		std::vector<float> recBuffer;         // recorded/working buffer
		std::string sampleName = "Empty";
		std::string samplePath;
		std::string sampleRelativePath;
		// playback
		double phase = 0.0;
		int currentStep = 0;
		int repeatRemaining = 0;
		bool playing = false;
		bool recording = false;
		bool armed = false;
		float env = 1.f;
		int lastStepIndex = -1;
		// slicing
		std::vector<double> slicePoints; // normalized 0..1
		// patterns
		std::array<Bank, NUM_BANKS> banks;
		int selectedBank = 0;
		int selectedPattern = 0;
		int patternStepCount = 16;
		int sliceCount = 16;
		int sliceMode = 0; // 0 equal 1 transient 2 manual
	};

	enum ParamId {
		// per slot
		ENUMS(SPEED_PARAM, NUM_SLOTS),
		ENUMS(PITCH_PARAM, NUM_SLOTS),
		ENUMS(VOLUME_PARAM, NUM_SLOTS),
		ENUMS(PAN_PARAM, NUM_SLOTS),
		ENUMS(SLICECOUNT_PARAM, NUM_SLOTS),
		ENUMS(CROSSFADE_PARAM, NUM_SLOTS),
		ENUMS(START_PARAM, NUM_SLOTS),
		ENUMS(END_PARAM, NUM_SLOTS),
		ENUMS(REVERSE_PARAM, NUM_SLOTS),
		ENUMS(LOOP_PARAM, NUM_SLOTS),
		ENUMS(LINK_PARAM, NUM_SLOTS),
		ENUMS(MUTE_PARAM, NUM_SLOTS),
		ENUMS(RECORD_PARAM, NUM_SLOTS),
		ENUMS(PLAY_PARAM, NUM_SLOTS),
		ENUMS(STOP_PARAM, NUM_SLOTS),
		ENUMS(SLICEMODE_PARAM, NUM_SLOTS),
		ENUMS(PATTERNLEN_PARAM, NUM_SLOTS),
		ENUMS(BANK_PARAM, NUM_SLOTS),
		ENUMS(PATTERN_PARAM, NUM_SLOTS),
		// global
		SYNC_PARAM,
		LOOPLEN_PARAM,
		OVERDUB_PARAM,
		MONITOR_PARAM,
		RECTHRESH_PARAM,
		TRANSTHRESH_PARAM,
		CLEARALL_PARAM,
		// editor selection
		EDIT_SLOT_PARAM,
		EDIT_BANK_PARAM,
		EDIT_PATTERN_PARAM,
		EDIT_STEP_PARAM,
		EDIT_STEP_SLICE_PARAM,
		EDIT_STEP_PITCH_PARAM,
		EDIT_STEP_VOLUME_PARAM,
		EDIT_STEP_REVERSE_PARAM,
		EDIT_STEP_REPEAT_PARAM,
		EDIT_STEP_PROB_PARAM,
		EDIT_STEP_MUTE_PARAM,
		APPLY_STEP_PARAM,
		PARAMS_LEN
	};
	enum InputId {
		AUDIO_INPUT,
		CLOCK_INPUT,
		GATE_INPUT,
		PITCHCV_INPUT,
		CV1_INPUT,
		CV2_INPUT,
		CV3_INPUT,
		CV4_INPUT,
		ENUMS(SPEED_CV_INPUT, NUM_SLOTS),
		ENUMS(SLOT_PITCH_CV_INPUT, NUM_SLOTS),
		ENUMS(VOLUME_CV_INPUT, NUM_SLOTS),
		ENUMS(PAN_CV_INPUT, NUM_SLOTS),
		ENUMS(SLICECOUNT_CV_INPUT, NUM_SLOTS),
		ENUMS(START_CV_INPUT, NUM_SLOTS),
		ENUMS(END_CV_INPUT, NUM_SLOTS),
		ENUMS(CROSSFADE_CV_INPUT, NUM_SLOTS),
		ENUMS(REVERSE_CV_INPUT, NUM_SLOTS),
		ENUMS(LOOP_CV_INPUT, NUM_SLOTS),
		ENUMS(MUTE_CV_INPUT, NUM_SLOTS),
		ENUMS(PATTERNLEN_CV_INPUT, NUM_SLOTS),
		ENUMS(BANK_CV_INPUT, NUM_SLOTS),
		ENUMS(PATTERN_CV_INPUT, NUM_SLOTS),
		INPUTS_LEN
	};
	enum OutputId {
		ENUMS(OUT_OUTPUT, NUM_SLOTS),
		MIX_LEFT_OUTPUT,
		MIX_RIGHT_OUTPUT,
		GATE_OUT_OUTPUT,
		OUTPUTS_LEN
	};
	enum LightId { LIGHTS_LEN };

	Slot slots[NUM_SLOTS];
	std::mutex stateMutex;
	dsp::SchmittTrigger clockTrig;
	dsp::SchmittTrigger gateTrig;
	dsp::SchmittTrigger recordTrig[NUM_SLOTS];
	dsp::SchmittTrigger playTrig[NUM_SLOTS];
	dsp::SchmittTrigger stopTrig[NUM_SLOTS];
	dsp::SchmittTrigger clearTrig;
	dsp::SchmittTrigger applyStepTrig;
	dsp::PulseGenerator sliceGatePulse;


	// Spoken step position (Dec 2026): the stored value stays the global
	// step 1-64; the display speaks the step within its bar plus the bar
	// number, e.g. global 34 speaks as "2, Bar 3" ("Step 2 Bar 3" typed
	// entry is parsed back to the global value, as is a plain number).
	struct StepBarQuantity : ParamQuantity {
		std::string getDisplayValueString() override {
			int g = (int) std::round(getValue());
			g = g < 1 ? 1 : (g > 64 ? 64 : g);
			return string::f("%d, Bar %d", (g - 1) % 16 + 1, (g - 1) / 16 + 1);
		}
		void setDisplayValueString(std::string s) override {
			std::string low = s;
			for (char& c : low) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
			int nums[4]; int poss[4]; int n = 0;
			for (size_t i = 0; i < low.size() && n < 4;) {
				if (low[i] >= '0' && low[i] <= '9') {
					int v = 0; size_t start = i;
					while (i < low.size() && low[i] >= '0' && low[i] <= '9') { v = v * 10 + (low[i] - '0'); i++; }
					nums[n] = v; poss[n] = (int) start; n++;
				} else i++;
			}
			if (n == 0) return;
			int global;
			if (n >= 2) {
				size_t barPos = low.find("bar");
				int barIdx = -1;
				if (barPos != std::string::npos) {
					for (int i = 0; i < n; i++) if (poss[i] > (int) barPos) { barIdx = i; break; }
					if (barIdx < 0) barIdx = n - 1;
				} else barIdx = 1;
				int stepIdx = (barIdx == 0) ? 1 : 0;
				int bar = nums[barIdx] < 1 ? 1 : (nums[barIdx] > 4 ? 4 : nums[barIdx]);
				int step = nums[stepIdx] < 1 ? 1 : (nums[stepIdx] > 16 ? 16 : nums[stepIdx]);
				global = (bar - 1) * 16 + step;
			} else {
				global = nums[0] < 1 ? 1 : (nums[0] > 64 ? 64 : nums[0]);
			}
			setValue((float) global);
		}
	};

	BreakMangler() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		for (int i=0;i<NUM_SLOTS;i++) {
			initSlot(i);
			configParam(SPEED_PARAM+i,0.25f,4.f,1.f,string::f("Slot %d Speed",i+1),"x");
			configParam(PITCH_PARAM+i,-24.f,24.f,0.f,string::f("Slot %d Pitch",i+1)," st");
			configParam(VOLUME_PARAM+i,0.f,2.f,1.f,string::f("Slot %d Volume",i+1),"",2.f,60.f);
			configParam(PAN_PARAM+i,-1.f,1.f,0.f,string::f("Slot %d Pan",i+1));
			configParam(SLICECOUNT_PARAM+i,2.f,64.f,16.f,string::f("Slot %d Slice Count",i+1));
			getParamQuantity(SLICECOUNT_PARAM+i)->snapEnabled=true;
			configParam(CROSSFADE_PARAM+i,0.f,1.f,0.f,string::f("Slot %d Crossfade",i+1),"%",0.f,100.f);
			configParam(START_PARAM+i,0.f,1.f,0.f,string::f("Slot %d Start",i+1),"%",0.f,100.f);
			configParam(END_PARAM+i,0.f,1.f,1.f,string::f("Slot %d End",i+1),"%",0.f,100.f);
			configSwitch(REVERSE_PARAM+i,0.f,1.f,0.f,string::f("Slot %d Reverse",i+1),{"Off","On"});
			configSwitch(LOOP_PARAM+i,0.f,1.f,1.f,string::f("Slot %d Loop",i+1),{"Off","On"});
			configSwitch(LINK_PARAM+i,0.f,1.f,1.f,string::f("Slot %d Link Speed/Pitch",i+1),{"Off","On"});
			configSwitch(MUTE_PARAM+i,0.f,1.f,0.f,string::f("Slot %d Mute",i+1),{"Off","On"});
			configButton(RECORD_PARAM+i,string::f("Slot %d Record",i+1));
			configButton(PLAY_PARAM+i,string::f("Slot %d Play",i+1));
			configButton(STOP_PARAM+i,string::f("Slot %d Stop",i+1));
			configSwitch(SLICEMODE_PARAM+i,0.f,2.f,0.f,string::f("Slot %d Slice Mode",i+1),{"Equal","Transient","Manual"});
			configParam(PATTERNLEN_PARAM+i,1.f,64.f,16.f,string::f("Slot %d Pattern Length",i+1)); getParamQuantity(PATTERNLEN_PARAM+i)->snapEnabled=true;
			configParam(BANK_PARAM+i,1.f,4.f,1.f,string::f("Slot %d Bank",i+1)); getParamQuantity(BANK_PARAM+i)->snapEnabled=true;
			configParam(PATTERN_PARAM+i,1.f,8.f,1.f,string::f("Slot %d Pattern",i+1)); getParamQuantity(PATTERN_PARAM+i)->snapEnabled=true;
			configOutput(OUT_OUTPUT+i,string::f("Slot %d Audio",i+1));
			configInput(SPEED_CV_INPUT+i, string::f("Slot %d Speed CV", i+1));
			configInput(SLOT_PITCH_CV_INPUT+i, string::f("Slot %d Pitch CV", i+1));
			configInput(VOLUME_CV_INPUT+i, string::f("Slot %d Volume CV", i+1));
			configInput(PAN_CV_INPUT+i, string::f("Slot %d Pan CV", i+1));
			configInput(SLICECOUNT_CV_INPUT+i, string::f("Slot %d Slice Count CV", i+1));
			configInput(START_CV_INPUT+i, string::f("Slot %d Start CV", i+1));
			configInput(END_CV_INPUT+i, string::f("Slot %d End CV", i+1));
			configInput(CROSSFADE_CV_INPUT+i, string::f("Slot %d Crossfade CV", i+1));
			configInput(REVERSE_CV_INPUT+i, string::f("Slot %d Reverse CV", i+1));
			configInput(LOOP_CV_INPUT+i, string::f("Slot %d Loop CV", i+1));
			configInput(MUTE_CV_INPUT+i, string::f("Slot %d Mute CV", i+1));
			configInput(PATTERNLEN_CV_INPUT+i, string::f("Slot %d Pattern Length CV", i+1));
			configInput(BANK_CV_INPUT+i, string::f("Slot %d Bank CV", i+1));
			configInput(PATTERN_CV_INPUT+i, string::f("Slot %d Pattern CV", i+1));
		}
		configSwitch(SYNC_PARAM,0.f,1.f,1.f,"Sync to Clock",{"Off","On"});
		configParam(LOOPLEN_PARAM,1.f,32.f,4.f,"Loop Length Beats");
		getParamQuantity(LOOPLEN_PARAM)->snapEnabled=true;
		configSwitch(OVERDUB_PARAM,0.f,1.f,0.f,"Overdub",{"Off","On"});
		configSwitch(MONITOR_PARAM,0.f,1.f,1.f,"Input Monitoring",{"Off","On"});
		configParam(RECTHRESH_PARAM,-60.f,0.f,-40.f,"Record Threshold"," dB");
		configParam(TRANSTHRESH_PARAM,1.0f,5.0f,1.5f,"Transient Threshold","x");
		configButton(CLEARALL_PARAM,"Clear All");

		configParam(EDIT_SLOT_PARAM,1.f,(float)NUM_SLOTS,1.f,"Edit Slot"); getParamQuantity(EDIT_SLOT_PARAM)->snapEnabled=true;
		configParam(EDIT_BANK_PARAM,1.f,4.f,1.f,"Edit Bank"); getParamQuantity(EDIT_BANK_PARAM)->snapEnabled=true;
		configParam(EDIT_PATTERN_PARAM,1.f,8.f,1.f,"Edit Pattern"); getParamQuantity(EDIT_PATTERN_PARAM)->snapEnabled=true;
		configParam<StepBarQuantity>(EDIT_STEP_PARAM,1.f,64.f,1.f,"Edit Step"); getParamQuantity(EDIT_STEP_PARAM)->snapEnabled=true;
		configParam(EDIT_STEP_SLICE_PARAM,0.f,63.f,0.f,"Step Slice Index"); getParamQuantity(EDIT_STEP_SLICE_PARAM)->snapEnabled=true;
		configParam(EDIT_STEP_PITCH_PARAM,-24.f,24.f,0.f,"Step Pitch"," st");
		configParam(EDIT_STEP_VOLUME_PARAM,0.f,1.f,1.f,"Step Volume","%",0.f,100.f);
		configSwitch(EDIT_STEP_REVERSE_PARAM,0.f,1.f,0.f,"Step Reverse",{"Off","On"});
		configParam(EDIT_STEP_REPEAT_PARAM,1.f,8.f,1.f,"Step Repeat"); getParamQuantity(EDIT_STEP_REPEAT_PARAM)->snapEnabled=true;
		configParam(EDIT_STEP_PROB_PARAM,0.f,1.f,1.f,"Step Probability","%",0.f,100.f);
		configSwitch(EDIT_STEP_MUTE_PARAM,0.f,1.f,0.f,"Step Mute",{"Off","On"});
		configButton(APPLY_STEP_PARAM,"Apply Step Edit");

		configInput(AUDIO_INPUT,"Audio In");
		configInput(CLOCK_INPUT,"Clock In");
		configInput(GATE_INPUT,"Gate In");
		configInput(PITCHCV_INPUT,"Pitch CV In");
		configInput(CV1_INPUT,"CV In 1");
		configInput(CV2_INPUT,"CV In 2");
		configInput(CV3_INPUT,"CV In 3");
		configInput(CV4_INPUT,"CV In 4");
		configOutput(MIX_LEFT_OUTPUT,"Mix Left");
		configOutput(MIX_RIGHT_OUTPUT,"Mix Right");
		configOutput(GATE_OUT_OUTPUT,"Gate Out");
	}

	void initSlot(int i) {
		slots[i] = Slot();
		slots[i].sampleName = string::f("Slot %d", i+1);
		for (int b=0;b<NUM_BANKS;b++) for (int p=0;p<NUM_PATTERNS;p++) {
			slots[i].banks[b].patterns[p] = Pattern();
			slots[i].banks[b].patterns[p].name = string::f("B%d P%d", b+1, p+1);
			for (int s=0;s<16;s++) { slots[i].banks[b].patterns[p].steps[s].sliceIndex = s % 16; }
		}
		recalcSlices(i);
	}

	void recalcSlices(int i) {
		Slot& sl = slots[i];
		int count = clamp(sl.sliceCount, 2, MAX_SLICES);
		if (sl.sliceMode == 2 && (int)sl.slicePoints.size() == count+1) return; // manual
		sl.slicePoints.clear();
		if (sl.sliceMode == 1 && !sl.recBuffer.empty()) {
			// simple transient detection: energy jumps
			float thresh = params[TRANSTHRESH_PARAM].getValue();
			std::vector<int> hits;
			hits.push_back(0);
			int window = std::max(256, (int)sl.recBuffer.size()/ std::max(1, count*8));
			float prevE = 0.f;
			for (int pos=window; pos < (int)sl.recBuffer.size()-window; pos += window) {
				float e = 0.f;
				for (int k=0;k<window;k++) { float v = sl.recBuffer[pos+k]; e += v*v; }
				e /= (float)window;
				if (prevE > 0.f && e > prevE * thresh && (hits.empty() || pos - hits.back() > (int)sl.recBuffer.size()/(count*2))) {
					hits.push_back(pos);
					if ((int)hits.size() >= count) break;
				}
				prevE = std::max(prevE*0.95f, e);
			}
			hits.push_back((int)sl.recBuffer.size()-1);
			std::sort(hits.begin(), hits.end());
			hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
			if ((int)hits.size() < count+1) {
				// fallback to equal
				sl.slicePoints.clear();
				for (int s=0;s<=count;s++) sl.slicePoints.push_back((double)s / (double)count);
				return;
			}
			for (int s=0;s<(int)hits.size() && (int)sl.slicePoints.size() < count+1; s++) sl.slicePoints.push_back((double)hits[s] / (double)std::max(1,(int)sl.recBuffer.size()-1));
			while ((int)sl.slicePoints.size() < count+1) sl.slicePoints.push_back(1.0);
			return;
		}
		for (int s=0;s<=count;s++) sl.slicePoints.push_back((double)s / (double)count);
	}

	void loadSampleToSlot(int i, const std::string& path) {
		auto buf = SampleBuffer::load(path);
		if (!buf || !buf->loaded()) return;
		std::lock_guard<std::mutex> lock(stateMutex);
		if (i<0||i>=NUM_SLOTS) return;
		slots[i].buffer = buf;
		slots[i].recBuffer = buf->left; // mono working buffer
		slots[i].samplePath = buf->path.empty() ? path : buf->path;
		slots[i].sampleRelativePath.clear();
		slots[i].sampleName = buf->name;
		slots[i].playing = true;
		slots[i].phase = 0.0;
		slots[i].currentStep = 0;
		recalcSlices(i);
	}

	Pattern& editPattern() {
		int slot = clamp((int)std::round(params[EDIT_SLOT_PARAM].getValue())-1,0,NUM_SLOTS-1);
		int bank = clamp((int)std::round(params[EDIT_BANK_PARAM].getValue())-1,0,NUM_BANKS-1);
		int pat = clamp((int)std::round(params[EDIT_PATTERN_PARAM].getValue())-1,0,NUM_PATTERNS-1);
		return slots[slot].banks[bank].patterns[pat];
	}
	Slot& editSlot() {
		int slot = clamp((int)std::round(params[EDIT_SLOT_PARAM].getValue())-1,0,NUM_SLOTS-1);
		return slots[slot];
	}

	void applyStepEditUnlocked() {
		Pattern& p = editPattern();
		int step = clamp((int)std::round(params[EDIT_STEP_PARAM].getValue())-1,0,MAX_STEPS-1);
		if ((int)p.steps.size() <= step) p.steps.resize(step+1);
		SliceStep st;
		st.sliceIndex = clamp((int)std::round(params[EDIT_STEP_SLICE_PARAM].getValue()),0,MAX_SLICES-1);
		st.pitch = params[EDIT_STEP_PITCH_PARAM].getValue();
		st.volume = clamp(params[EDIT_STEP_VOLUME_PARAM].getValue(),0.f,1.f);
		st.reverse = params[EDIT_STEP_REVERSE_PARAM].getValue() > 0.5f;
		st.repeatCount = clamp((int)std::round(params[EDIT_STEP_REPEAT_PARAM].getValue()),1,8);
		st.probability = clamp(params[EDIT_STEP_PROB_PARAM].getValue(),0.f,1.f);
		st.muted = params[EDIT_STEP_MUTE_PARAM].getValue() > 0.5f;
		p.steps[step] = st;
	}
	void applyStepEdit() {
		std::lock_guard<std::mutex> lock(stateMutex);
		applyStepEditUnlocked();
	}

	Pattern copiedPattern;
	bool hasCopiedPattern = false;
	SliceStep copiedStep;
	bool hasCopiedStep = false;

	void copyPattern() {
		std::lock_guard<std::mutex> lock(stateMutex);
		copiedPattern = editPattern();
		hasCopiedPattern = true;
	}
	void pastePattern() {
		std::lock_guard<std::mutex> lock(stateMutex);
		if (!hasCopiedPattern) return;
		editPattern() = copiedPattern;
	}
	void clearPattern() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Pattern& p = editPattern();
		int len = clamp((int)editSlot().patternStepCount,1,MAX_STEPS);
		p.steps.clear();
		p.steps.resize(len);
		for (int i=0;i<len;i++) { p.steps[i] = SliceStep(); p.steps[i].sliceIndex = i % std::max(1, editSlot().sliceCount); }
	}
	void randomizePattern() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Slot& sl = editSlot();
		Pattern& p = editPattern();
		int len = clamp(sl.patternStepCount,1,MAX_STEPS);
		p.steps.resize(len);
		for (int i=0;i<len;i++) {
			p.steps[i].sliceIndex = random::u32() % std::max(1, sl.sliceCount);
			p.steps[i].pitch = ((int)(random::u32()%5)-2) * 1.f; // small pitch variation
			p.steps[i].volume = 0.7f + 0.3f * random::uniform();
			p.steps[i].reverse = (random::uniform() < 0.15f);
			p.steps[i].repeatCount = (random::uniform() < 0.1f) ? 2 : 1;
			p.steps[i].probability = (random::uniform() < 0.1f) ? 0.5f : 1.f;
			p.steps[i].muted = false;
		}
	}
	void setPatternLengthFromEditStep() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Slot& sl = editSlot();
		int len = clamp((int)std::round(params[EDIT_STEP_PARAM].getValue()),1,MAX_STEPS);
		sl.patternStepCount = len;
		Pattern& p = editPattern();
		if ((int)p.steps.size() < len) p.steps.resize(len);
	}
	void copyStep() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Pattern& p = editPattern();
		int step = clamp((int)std::round(params[EDIT_STEP_PARAM].getValue())-1,0,MAX_STEPS-1);
		if ((int)p.steps.size() <= step) p.steps.resize(step+1);
		copiedStep = p.steps[step];
		hasCopiedStep = true;
	}
	void pasteStep() {
		std::lock_guard<std::mutex> lock(stateMutex);
		if (!hasCopiedStep) return;
		Pattern& p = editPattern();
		int step = clamp((int)std::round(params[EDIT_STEP_PARAM].getValue())-1,0,MAX_STEPS-1);
		if ((int)p.steps.size() <= step) p.steps.resize(step+1);
		p.steps[step] = copiedStep;
	}
	void clearStep() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Pattern& p = editPattern();
		int step = clamp((int)std::round(params[EDIT_STEP_PARAM].getValue())-1,0,MAX_STEPS-1);
		if ((int)p.steps.size() <= step) p.steps.resize(step+1);
		p.steps[step] = SliceStep();
		p.steps[step].sliceIndex = step % std::max(1, editSlot().sliceCount);
	}
	void resetSelectedSlotSlicesToEqual() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Slot& sl = editSlot();
		sl.sliceMode = 0;
		recalcSlices(clamp((int)std::round(params[EDIT_SLOT_PARAM].getValue())-1,0,NUM_SLOTS-1));
	}
	void detectTransientsSelectedSlot() {
		std::lock_guard<std::mutex> lock(stateMutex);
		Slot& sl = editSlot();
		sl.sliceMode = 1;
		recalcSlices(clamp((int)std::round(params[EDIT_SLOT_PARAM].getValue())-1,0,NUM_SLOTS-1));
	}

	void process(const ProcessArgs& args) override {
		if (clearTrig.process(params[CLEARALL_PARAM].getValue())) {
			for (int i=0;i<NUM_SLOTS;i++) initSlot(i);
		}
		if (applyStepTrig.process(params[APPLY_STEP_PARAM].getValue())) {
			applyStepEditUnlocked();
		}

		// handle per-slot buttons
		for (int i=0;i<NUM_SLOTS;i++) {
			if (recordTrig[i].process(params[RECORD_PARAM+i].getValue())) {
				bool wasRecording = slots[i].recording;
				slots[i].recording = !slots[i].recording;
				if (slots[i].recording) {
					slots[i].armed = false;
					slots[i].playing = false;
					slots[i].recBuffer.clear();
					slots[i].sampleName = string::f("Recording Slot %d", i+1);
					slots[i].samplePath.clear();
					slots[i].sampleRelativePath.clear();
				} else if (wasRecording) {
					// finalize recording
					slots[i].armed = false;
					slots[i].phase = 0.0;
					slots[i].currentStep = 0;
					// cheap equal slices; transient can be recalculated from menu
					slots[i].slicePoints.clear();
					int count = clamp(slots[i].sliceCount, 2, MAX_SLICES);
					for (int s0=0; s0<=count; s0++) slots[i].slicePoints.push_back((double)s0/(double)count);
				}
			}
			if (playTrig[i].process(params[PLAY_PARAM+i].getValue())) {
				slots[i].playing = true; slots[i].recording = false;
			}
			if (stopTrig[i].process(params[STOP_PARAM+i].getValue())) {
				slots[i].playing = false; slots[i].recording = false;
			}
		}

		// recording (mono from audio in)
		float in = inputs[AUDIO_INPUT].isConnected() ? inputs[AUDIO_INPUT].getVoltage() / 5.f : 0.f;
		bool overdub = params[OVERDUB_PARAM].getValue() > 0.5f;
		bool monitor = params[MONITOR_PARAM].getValue() > 0.5f;
		float threshDb = params[RECTHRESH_PARAM].getValue();
		float threshLin = std::pow(10.f, threshDb / 20.f);
		for (int i=0;i<NUM_SLOTS;i++) {
			Slot& sl = slots[i];
			if (sl.recording) {
				bool started = !sl.recBuffer.empty() || sl.armed;
				if (!started && std::fabs(in) >= threshLin) sl.armed = true;
				if (sl.armed || started) {
					if (overdub && !sl.recBuffer.empty()) {
						// overdub at current phase position
						size_t pos = (size_t)clamp((int)std::floor(sl.phase), 0, (int)sl.recBuffer.size()-1);
						sl.recBuffer[pos] = clamp(sl.recBuffer[pos] + in, -1.f, 1.f);
						sl.phase += 1.0;
						if (sl.phase >= (double)sl.recBuffer.size()) sl.phase = 0.0;
					} else {
						if (sl.recBuffer.size() < (size_t)(args.sampleRate * 60 * 2)) // 2 min cap
							sl.recBuffer.push_back(clamp(in, -1.f, 1.f));
					}
				}
			}
		}

		bool sync = params[SYNC_PARAM].getValue() > 0.5f;
		int globalLoopLen = clamp((int)std::round(params[LOOPLEN_PARAM].getValue()), 1, 32);
		bool clock = clockTrig.process(inputs[CLOCK_INPUT].getVoltage());
		bool gateIn = gateTrig.process(inputs[GATE_INPUT].getVoltage());
		if (gateIn) {
			for (int i=0;i<NUM_SLOTS;i++) { slots[i].playing = true; slots[i].recording = false; }
		}

		float mixL=0.f, mixR=0.f;
		for (int i=0;i<NUM_SLOTS;i++) {
			Slot& sl = slots[i];
			int sliceCount = clamp((int)std::round(params[SLICECOUNT_PARAM+i].getValue() + (inputs[SLICECOUNT_CV_INPUT+i].isConnected() ? inputs[SLICECOUNT_CV_INPUT+i].getVoltage()*6.2f : 0.f)),2,MAX_SLICES);
			int sliceMode = clamp((int)std::round(params[SLICEMODE_PARAM+i].getValue()),0,2);
			// update counts/mode; slice points are recalculated on record stop/menu actions
			if (sl.sliceCount != sliceCount) {
				sl.sliceCount = sliceCount;
				// cheap equal-slice fallback
				sl.slicePoints.clear();
				for (int s0i=0;s0i<=sliceCount;s0i++) sl.slicePoints.push_back((double)s0i/(double)sliceCount);
			}
			sl.sliceMode = sliceMode;
			sl.patternStepCount = clamp((int)std::round(params[PATTERNLEN_PARAM+i].getValue() + (inputs[PATTERNLEN_CV_INPUT+i].isConnected() ? inputs[PATTERNLEN_CV_INPUT+i].getVoltage()*6.3f : 0.f)),1,MAX_STEPS);
			// In sync mode, LOOPLEN can cap the effective step count if smaller.
			int effectiveStepCount = sl.patternStepCount;
			if (sync) effectiveStepCount = std::min(effectiveStepCount, std::max(1, globalLoopLen * 4));
			sl.selectedBank = clamp((int)std::round(params[BANK_PARAM+i].getValue() + (inputs[BANK_CV_INPUT+i].isConnected() ? inputs[BANK_CV_INPUT+i].getVoltage()*0.4f : 0.f)) - 1,0,NUM_BANKS-1);
			sl.selectedPattern = clamp((int)std::round(params[PATTERN_PARAM+i].getValue() + (inputs[PATTERN_CV_INPUT+i].isConnected() ? inputs[PATTERN_CV_INPUT+i].getVoltage()*0.8f : 0.f)) - 1,0,NUM_PATTERNS-1);
			float speed = clamp(params[SPEED_PARAM+i].getValue()
				+ (inputs[CV1_INPUT].isConnected()?inputs[CV1_INPUT].getVoltage()*0.2f:0.f)
				+ (inputs[SPEED_CV_INPUT+i].isConnected()?inputs[SPEED_CV_INPUT+i].getVoltage()*0.2f:0.f), 0.25f, 4.f);
			float pitch = params[PITCH_PARAM+i].getValue()
				+ (inputs[PITCHCV_INPUT].isConnected() ? inputs[PITCHCV_INPUT].getVoltage()*12.f : 0.f)
				+ (inputs[CV2_INPUT].isConnected()?inputs[CV2_INPUT].getVoltage()*2.f:0.f)
				+ (inputs[SLOT_PITCH_CV_INPUT+i].isConnected()?inputs[SLOT_PITCH_CV_INPUT+i].getVoltage()*12.f:0.f);
			bool link = params[LINK_PARAM+i].getValue() > 0.5f;
			if (link) { pitch += (speed - 1.f) * 12.f; }
			float vol = clamp(params[VOLUME_PARAM+i].getValue()
				+ (inputs[CV4_INPUT].isConnected()?inputs[CV4_INPUT].getVoltage()*0.2f:0.f)
				+ (inputs[VOLUME_CV_INPUT+i].isConnected()?inputs[VOLUME_CV_INPUT+i].getVoltage()*0.2f:0.f),0.f,2.f);
			float pan = clamp(params[PAN_PARAM+i].getValue() + (inputs[PAN_CV_INPUT+i].isConnected()?inputs[PAN_CV_INPUT+i].getVoltage()*0.2f:0.f),-1.f,1.f);
			bool rev = (params[REVERSE_PARAM+i].getValue() > 0.5f) ^ (inputs[REVERSE_CV_INPUT+i].isConnected() && inputs[REVERSE_CV_INPUT+i].getVoltage() > 1.f);
			bool loop = (params[LOOP_PARAM+i].getValue() > 0.5f);
			if (inputs[LOOP_CV_INPUT+i].isConnected()) loop = inputs[LOOP_CV_INPUT+i].getVoltage() > 1.f;
			bool mute = (params[MUTE_PARAM+i].getValue() > 0.5f);
			if (inputs[MUTE_CV_INPUT+i].isConnected()) mute = inputs[MUTE_CV_INPUT+i].getVoltage() > 1.f;
			float crossfade = clamp(params[CROSSFADE_PARAM+i].getValue() + (inputs[CROSSFADE_CV_INPUT+i].isConnected()?inputs[CROSSFADE_CV_INPUT+i].getVoltage()*0.1f:0.f),0.f,1.f);
			float start = clamp(params[START_PARAM+i].getValue() + (inputs[START_CV_INPUT+i].isConnected()?inputs[START_CV_INPUT+i].getVoltage()*0.1f:0.f),0.f,1.f);
			float endp = clamp(params[END_PARAM+i].getValue() + (inputs[END_CV_INPUT+i].isConnected()?inputs[END_CV_INPUT+i].getVoltage()*0.1f:0.f),0.f,1.f);
			if (endp < start) std::swap(start,endp);
			if (endp-start < 0.001f) endp = std::min(1.f,start+0.001f);

			float out = 0.f;
			const std::vector<float>* buf = nullptr;
			{
				std::lock_guard<std::mutex> lock(stateMutex);
				if (!sl.recBuffer.empty()) buf = &sl.recBuffer;
			}
			// also support loaded buffer when no recBuffer
			std::shared_ptr<SampleBuffer> loaded;
			if (!buf) { std::lock_guard<std::mutex> lock(stateMutex); loaded = sl.buffer; }

			// advance pattern step on clock when synced
			if (sync && clock && sl.playing) {
				sl.currentStep = (sl.currentStep + 1) % std::max(1, effectiveStepCount);
				sliceGatePulse.trigger(0.001f);
				// set phase to selected slice start
				if (buf && !buf->empty()) {
					Pattern& p = sl.banks[clamp(sl.selectedBank,0,NUM_BANKS-1)].patterns[clamp(sl.selectedPattern,0,NUM_PATTERNS-1)];
					if (p.steps.empty()) p.steps.resize(16);
					SliceStep stp = p.steps[clamp(sl.currentStep,0,(int)p.steps.size()-1)];
					int sliceOffset = inputs[CV3_INPUT].isConnected() ? (int)std::round(inputs[CV3_INPUT].getVoltage() * 2.f) : 0;
					int si = clamp(stp.sliceIndex + sliceOffset, 0, std::max(0, sl.sliceCount-1));
					double s0 = ((double)si / (double)sl.sliceCount);
					double s1 = ((double)(si+1) / (double)sl.sliceCount);
					size_t a = (size_t)std::floor((start + (endp-start)*s0) * (buf->size()-1));
					size_t b = (size_t)std::floor((start + (endp-start)*s1) * (buf->size()-1));
					sl.phase = stp.reverse ? (double)b : (double)a;
					sl.repeatRemaining = std::max(0, stp.repeatCount-1);
				}
			}

			if (sl.playing && !mute) {
				if (buf && !buf->empty()) {
					Pattern& p = sl.banks[clamp(sl.selectedBank,0,NUM_BANKS-1)].patterns[clamp(sl.selectedPattern,0,NUM_PATTERNS-1)];
					if (p.steps.empty()) p.steps.resize(16);
					SliceStep stp = p.steps[clamp(sl.currentStep,0,(int)p.steps.size()-1)];
					if (stp.muted || (random::uniform() > stp.probability)) {
						out = 0.f;
					} else {
						int sliceOffset = inputs[CV3_INPUT].isConnected() ? (int)std::round(inputs[CV3_INPUT].getVoltage() * 2.f) : 0;
					int si = clamp(stp.sliceIndex + sliceOffset, 0, std::max(0, sl.sliceCount-1));
						double s0n = ((double)si / (double)sl.sliceCount);
						double s1n = ((double)(si+1) / (double)sl.sliceCount);
						size_t a = (size_t)std::floor((start + (endp-start)*s0n) * (buf->size()-1));
						size_t b = (size_t)std::floor((start + (endp-start)*s1n) * (buf->size()-1));
						if (b <= a) b = std::min(buf->size()-1, a+1);
						double ppos = std::min((double)b, std::max((double)a, sl.phase));
						size_t i0 = (size_t)clamp((int)std::floor(ppos), 0, (int)buf->size()-1);
						size_t i1 = std::min(i0+1, buf->size()-1);
						float frac = (float)(ppos - std::floor(ppos));
						out = (*buf)[i0] + ((*buf)[i1]-(*buf)[i0])*frac;
						// simple crossfade at slice edges
						if (crossfade > 0.0001f) {
							double sliceLen = std::max(1.0, (double)b - (double)a);
							double fadeSamps = sliceLen * crossfade * 0.25;
							double distIn = ppos - (double)a;
							double distOut = (double)b - ppos;
							float fade = 1.f;
							if (distIn < fadeSamps) fade = std::min(fade, (float)(distIn / std::max(1.0, fadeSamps)));
							if (distOut < fadeSamps) fade = std::min(fade, (float)(distOut / std::max(1.0, fadeSamps)));
							out *= clamp(fade, 0.f, 1.f);
						}
						double stepPitch = pitch + stp.pitch;
						double rate = std::pow(2.0, stepPitch / 12.0) * speed;
						bool stepRev = rev ^ stp.reverse;
						if (stepRev) sl.phase -= rate; else sl.phase += rate;
						if ((!stepRev && sl.phase >= (double)b) || (stepRev && sl.phase <= (double)a)) {
							if (sl.repeatRemaining > 0) {
								sl.repeatRemaining--;
								sl.phase = stepRev ? (double)b : (double)a;
							} else if (!sync) {
								sl.currentStep = (sl.currentStep + 1) % std::max(1, sl.patternStepCount);
								SliceStep nstp = p.steps[clamp(sl.currentStep,0,(int)p.steps.size()-1)];
								int nsi = clamp(nstp.sliceIndex, 0, std::max(0, sl.sliceCount-1));
								double ns0 = ((double)nsi / (double)sl.sliceCount);
								double ns1 = ((double)(nsi+1) / (double)sl.sliceCount);
								size_t na = (size_t)std::floor((start + (endp-start)*ns0) * (buf->size()-1));
								size_t nb = (size_t)std::floor((start + (endp-start)*ns1) * (buf->size()-1));
								sl.phase = nstp.reverse ? (double)nb : (double)na;
								sl.repeatRemaining = std::max(0, nstp.repeatCount-1);
							} else {
								sl.phase = stepRev ? (double)a : (double)b;
								if (!loop) { /* hold */ }
							}
						}
						out *= stp.volume * vol;
					}
				} else if (loaded && loaded->loaded()) {
					// simple playback of loaded sample
					double ppos = sl.phase;
					if (ppos < 0) ppos = 0;
					if (ppos >= (double)loaded->frames()) ppos = loaded->frames()-1;
					out = loaded->sampleL(ppos) * vol;
					double rate = std::pow(2.0, pitch / 12.0) * speed * ((double)loaded->sampleRate / std::max(1.0,(double)args.sampleRate));
					sl.phase += rev ? -rate : rate;
					double sFrame = start * (loaded->frames()-1);
					double eFrame = endp * (loaded->frames()-1);
					if (!rev && sl.phase >= eFrame) { if (loop) sl.phase = sFrame; else { sl.playing=false; sl.phase=eFrame; } }
					if (rev && sl.phase <= sFrame) { if (loop) sl.phase = eFrame; else { sl.playing=false; sl.phase=sFrame; } }
				}
			}

			float l = out * (1.f - clamp(pan,0.f,1.f));
			float r = out * (1.f + clamp(pan,-1.f,0.f));
			outputs[OUT_OUTPUT+i].setVoltage(clamp((l+r)*0.5f*5.f,-10.f,10.f));
			mixL += l; mixR += r;
		}
		// mix outputs
		bool leftConnected = outputs[MIX_LEFT_OUTPUT].isConnected();
		bool rightConnected = outputs[MIX_RIGHT_OUTPUT].isConnected();
		float outMixL=mixL, outMixR=mixR;
		if (leftConnected && !rightConnected) { outMixL = (mixL+mixR)*0.5f; outMixR=0.f; }
		else if (!leftConnected && rightConnected) { outMixR=(mixL+mixR)*0.5f; outMixL=0.f; }
		// Input monitoring (simple pass-through to mix)
		if (monitor && inputs[AUDIO_INPUT].isConnected()) {
			float mon = in * 0.5f;
			outMixL += mon; outMixR += mon;
		}
		outputs[MIX_LEFT_OUTPUT].setVoltage(clamp(outMixL*5.f,-10.f,10.f));
		outputs[MIX_RIGHT_OUTPUT].setVoltage(clamp(outMixR*5.f,-10.f,10.f));
		outputs[GATE_OUT_OUTPUT].setVoltage(sliceGatePulse.process(args.sampleTime) ? 10.f : 0.f);
	}

	void ensurePortableSamplePathsForSaveLocked() {
		const std::string patchDir = bmPatchDir();
		if (patchDir.empty()) return;
		const std::string samplesDir = system::join(patchDir, "Samples");
		system::createDirectories(samplesDir);
		for (int i = 0; i < NUM_SLOTS; i++) {
			std::string source = slots[i].samplePath;
			if (source.empty() && slots[i].buffer && slots[i].buffer->loaded() && !slots[i].buffer->path.empty()) source = slots[i].buffer->path;
			if (source.empty() && !slots[i].sampleRelativePath.empty()) {
				std::string resolved = system::join(patchDir, slots[i].sampleRelativePath);
				if (bmFileExists(resolved)) source = resolved;
			}
			if (source.empty()) continue;
			std::string samplesPrefix = samplesDir + "/";
			if (source.rfind(samplesPrefix, 0) == 0) {
				slots[i].sampleRelativePath = std::string("Samples/") + source.substr(samplesPrefix.size());
				if (slots[i].samplePath.empty()) slots[i].samplePath = source;
				continue;
			}
			if (!bmFileExists(source)) { if (slots[i].samplePath.empty()) slots[i].samplePath = source; continue; }
			std::string base = bmBasename(source); if (base.empty()) base = string::f("slot_%02d.wav", i + 1);
			std::string destBase = base; std::string dest = system::join(samplesDir, destBase);
			if (bmFileExists(dest) && dest != source) {
				std::size_t dot = base.find_last_of('.'); std::string stem = (dot == std::string::npos) ? base : base.substr(0, dot); std::string ext = (dot == std::string::npos) ? std::string() : base.substr(dot);
				destBase = stem + "__" + bmShortHash(source) + ext; dest = system::join(samplesDir, destBase);
				if (bmFileExists(dest) && dest != source) { destBase = stem + "__" + bmShortHash(source) + string::f("_s%02d", i + 1) + ext; dest = system::join(samplesDir, destBase); }
			}
			bool ok = bmFileExists(dest) || bmCopyFile(source, dest);
			if (ok) { slots[i].sampleRelativePath = std::string("Samples/") + destBase; if (slots[i].samplePath.empty()) slots[i].samplePath = source; }
			else { if (slots[i].samplePath.empty()) slots[i].samplePath = source; }
		}
	}

	// persistence
	json_t* dataToJson() override {
		std::unique_lock<std::mutex> lock(stateMutex, std::try_to_lock);
		if (!lock.owns_lock()) {
			// Don't block UI thread; autosave can retry later.
			return json_object();
		}
		ensurePortableSamplePathsForSaveLocked();
		json_t* root = json_object();
		json_t* slotsJ = json_array();
		for (int i=0;i<NUM_SLOTS;i++) {
			json_t* sJ = json_object();
			json_object_set_new(sJ, "samplePath", slots[i].samplePath.empty()?json_null():json_string(slots[i].samplePath.c_str()));
			json_object_set_new(sJ, "sampleRelativePath", slots[i].sampleRelativePath.empty()?json_string(""):json_string(slots[i].sampleRelativePath.c_str()));
			json_object_set_new(sJ, "sliceCount", json_integer(slots[i].sliceCount));
			json_object_set_new(sJ, "patternStepCount", json_integer(slots[i].patternStepCount));
			json_t* banksJ = json_array();
			for (int b=0;b<NUM_BANKS;b++) {
				json_t* bJ = json_array();
				for (int p=0;p<NUM_PATTERNS;p++) {
					json_t* pJ = json_array();
					for (auto& st : slots[i].banks[b].patterns[p].steps) {
						json_t* stJ = json_object();
						json_object_set_new(stJ,"i",json_integer(st.sliceIndex));
						json_object_set_new(stJ,"p",json_real(st.pitch));
						json_object_set_new(stJ,"v",json_real(st.volume));
						json_object_set_new(stJ,"r",json_boolean(st.reverse));
						json_object_set_new(stJ,"rep",json_integer(st.repeatCount));
						json_object_set_new(stJ,"pr",json_real(st.probability));
						json_object_set_new(stJ,"m",json_boolean(st.muted));
						json_array_append_new(pJ, stJ);
					}
					json_array_append_new(bJ, pJ);
				}
				json_array_append_new(banksJ, bJ);
			}
			json_object_set_new(sJ, "banks", banksJ);
			json_array_append_new(slotsJ, sJ);
		}
		json_object_set_new(root, "slots", slotsJ);
		return root;
	}

	void dataFromJson(json_t* root) override {
		if (!root) return;
		// Load sample paths outside lock
		struct PendingLoad { int slot; std::string absPath; std::string relPath; };
		std::vector<PendingLoad> loads;
		json_t* slotsJ = json_object_get(root, "slots");
		if (!json_is_array(slotsJ)) return;
		size_t n = std::min((size_t)NUM_SLOTS, json_array_size(slotsJ));
		const std::string patchDir = bmPatchDir();
		for (size_t i=0;i<n;i++) {
			json_t* sJ = json_array_get(slotsJ,i);
			std::string absPath; std::string relPath;
			json_t* pth = json_object_get(sJ,"samplePath");
			if (pth && json_is_string(pth)) { const char* p=json_string_value(pth); if(p&&*p) absPath = p; }
			json_t* rpJ = json_object_get(sJ,"sampleRelativePath");
			if (rpJ && json_is_string(rpJ)) { const char* rp=json_string_value(rpJ); if(rp&&*rp) relPath = rp; }
			if (!absPath.empty() || !relPath.empty()) loads.push_back({(int)i, absPath, relPath});
		}
		// Preload buffers (relative first, absolute fallback)
		struct LoadedBuf { int slot; std::shared_ptr<SampleBuffer> buf; std::string absPath; std::string relPath; };
		std::vector<LoadedBuf> loaded;
		for (auto& pl : loads) {
			std::vector<std::string> candidates;
			if (!pl.relPath.empty() && !patchDir.empty()) candidates.push_back(system::join(patchDir, pl.relPath));
			if (!pl.absPath.empty()) candidates.push_back(pl.absPath);
			for (size_t ci = 0; ci < candidates.size(); ci++) {
				const std::string& cand = candidates[ci];
				if (cand.empty()) continue;
				bool dup = false; for (size_t cj = 0; cj < ci; cj++) { if (candidates[cj] == cand) { dup = true; break; } }
				if (dup) continue;
				auto buf = SampleBuffer::load(cand);
				if (buf && buf->loaded()) { loaded.push_back({pl.slot, buf, pl.absPath, pl.relPath}); break; }
			}
			// If not loaded, keep paths so missing state is recoverable.
			if (std::none_of(loaded.begin(), loaded.end(), [&](const LoadedBuf& b){ return b.slot == pl.slot; })) {
				loaded.push_back({pl.slot, nullptr, pl.absPath, pl.relPath});
			}
		}
		std::lock_guard<std::mutex> lock(stateMutex);
		for (size_t i=0;i<n;i++) {
			json_t* sJ = json_array_get(slotsJ,i);
			json_t* sc = json_object_get(sJ,"sliceCount"); if (sc) slots[i].sliceCount = clamp((int)json_integer_value(sc),2,MAX_SLICES);
			json_t* psc = json_object_get(sJ,"patternStepCount"); if (psc) slots[i].patternStepCount = clamp((int)json_integer_value(psc),1,MAX_STEPS);
			json_t* banksJ = json_object_get(sJ,"banks");
			if (json_is_array(banksJ)) {
				size_t bc = std::min((size_t)NUM_BANKS, json_array_size(banksJ));
				for (size_t b=0;b<bc;b++) {
					json_t* bJ = json_array_get(banksJ,b);
					if (!json_is_array(bJ)) continue;
					size_t pc = std::min((size_t)NUM_PATTERNS, json_array_size(bJ));
					for (size_t p=0;p<pc;p++) {
						json_t* pJ = json_array_get(bJ,p);
						if (!json_is_array(pJ)) continue;
						size_t scount = std::min((size_t)MAX_STEPS, json_array_size(pJ));
						slots[i].banks[b].patterns[p].steps.resize(scount);
						for (size_t si=0; si<scount; si++) {
							json_t* stJ=json_array_get(pJ,si);
							auto& st=slots[i].banks[b].patterns[p].steps[si];
							json_t* ji=json_object_get(stJ,"i"); if(ji) st.sliceIndex=clamp((int)json_integer_value(ji),0,MAX_SLICES-1);
							json_t* jp=json_object_get(stJ,"p"); if(jp) st.pitch=(float)json_number_value(jp);
							json_t* jv=json_object_get(stJ,"v"); if(jv) st.volume=clamp((float)json_number_value(jv),0.f,1.f);
							json_t* jr=json_object_get(stJ,"r"); if(jr) st.reverse=json_boolean_value(jr);
							json_t* jrep=json_object_get(stJ,"rep"); if(jrep) st.repeatCount=clamp((int)json_integer_value(jrep),1,8);
							json_t* jpr=json_object_get(stJ,"pr"); if(jpr) st.probability=clamp((float)json_number_value(jpr),0.f,1.f);
							json_t* jm=json_object_get(stJ,"m"); if(jm) st.muted=json_boolean_value(jm);
						}
					}
				}
			}
			recalcSlices((int)i);
		}
		for (auto& lb : loaded) {
			if (lb.buf && lb.buf->loaded()) {
				slots[lb.slot].buffer = lb.buf;
				slots[lb.slot].recBuffer = lb.buf->left;
				slots[lb.slot].samplePath = lb.absPath.empty() ? lb.buf->path : lb.absPath;
				slots[lb.slot].sampleRelativePath = lb.relPath;
				slots[lb.slot].sampleName = lb.buf->name;
				slots[lb.slot].playing = true;
				slots[lb.slot].phase = 0.0;
				slots[lb.slot].currentStep = 0;
				recalcSlices(lb.slot);
			} else {
				// Missing file: retain paths for recovery, keep slot empty.
				slots[lb.slot].buffer.reset();
				slots[lb.slot].recBuffer.clear();
				slots[lb.slot].samplePath = lb.absPath;
				slots[lb.slot].sampleRelativePath = lb.relPath;
				slots[lb.slot].sampleName = "Empty";
				slots[lb.slot].playing = false;
			}
		}
	}
};

struct BreakManglerWidget : ModuleWidget {
	BreakManglerWidget(BreakMangler* module) {
		setModule(module);
		setPanel(createPanel(asset::plugin(pluginInstance, "res/BreakMangler.svg")));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// Inputs
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(8,20)), module, BreakMangler::AUDIO_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(18,20)), module, BreakMangler::CLOCK_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(28,20)), module, BreakMangler::GATE_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(38,20)), module, BreakMangler::PITCHCV_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(48,20)), module, BreakMangler::CV1_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(58,20)), module, BreakMangler::CV2_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(68,20)), module, BreakMangler::CV3_INPUT));
		addInput(createInputCentered<PJ301MPort>(mm2px(Vec(78,20)), module, BreakMangler::CV4_INPUT));

		// Global
		addParam(createParamCentered<CKSS>(mm2px(Vec(8,35)), module, BreakMangler::SYNC_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(18,35)), module, BreakMangler::LOOPLEN_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(28,35)), module, BreakMangler::OVERDUB_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(38,35)), module, BreakMangler::MONITOR_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(48,35)), module, BreakMangler::RECTHRESH_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(58,35)), module, BreakMangler::TRANSTHRESH_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(68,35)), module, BreakMangler::CLEARALL_PARAM));

		// Per-slot rows (grouped per slot for Rack Access: params, switches/buttons, output, then CV inputs)
		for (int i=0;i<BreakMangler::NUM_SLOTS;i++) {
			float y = 50.f + i*9.2f;
			// main params
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(8,y)), module, BreakMangler::SPEED_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(16,y)), module, BreakMangler::PITCH_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(24,y)), module, BreakMangler::VOLUME_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(32,y)), module, BreakMangler::PAN_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(40,y)), module, BreakMangler::SLICECOUNT_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(48,y)), module, BreakMangler::START_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(56,y)), module, BreakMangler::END_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(64,y)), module, BreakMangler::CROSSFADE_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(72,y)), module, BreakMangler::PATTERNLEN_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(80,y)), module, BreakMangler::BANK_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(88,y)), module, BreakMangler::PATTERN_PARAM+i));
			addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(96,y)), module, BreakMangler::SLICEMODE_PARAM+i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(104,y)), module, BreakMangler::REVERSE_PARAM+i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(110,y)), module, BreakMangler::LOOP_PARAM+i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(116,y)), module, BreakMangler::LINK_PARAM+i));
			addParam(createParamCentered<CKSS>(mm2px(Vec(122,y)), module, BreakMangler::MUTE_PARAM+i));
			addParam(createParamCentered<VCVButton>(mm2px(Vec(130,y)), module, BreakMangler::RECORD_PARAM+i));
			addParam(createParamCentered<VCVButton>(mm2px(Vec(136,y)), module, BreakMangler::PLAY_PARAM+i));
			addParam(createParamCentered<VCVButton>(mm2px(Vec(142,y)), module, BreakMangler::STOP_PARAM+i));
			// per-slot CV inputs
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(152,y)), module, BreakMangler::SPEED_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(160,y)), module, BreakMangler::SLOT_PITCH_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(168,y)), module, BreakMangler::VOLUME_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(176,y)), module, BreakMangler::PAN_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(184,y)), module, BreakMangler::SLICECOUNT_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(192,y)), module, BreakMangler::START_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(200,y)), module, BreakMangler::END_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(208,y)), module, BreakMangler::CROSSFADE_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(216,y)), module, BreakMangler::REVERSE_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(224,y)), module, BreakMangler::LOOP_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(232,y)), module, BreakMangler::MUTE_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(240,y)), module, BreakMangler::PATTERNLEN_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(248,y)), module, BreakMangler::BANK_CV_INPUT+i));
			addInput(createInputCentered<PJ301MPort>(mm2px(Vec(256,y)), module, BreakMangler::PATTERN_CV_INPUT+i));
			addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(266,y)), module, BreakMangler::OUT_OUTPUT+i));
		}

		// Pattern editor
		float ey=122.f;
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(8,ey)), module, BreakMangler::EDIT_SLOT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(18,ey)), module, BreakMangler::EDIT_BANK_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(28,ey)), module, BreakMangler::EDIT_PATTERN_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(38,ey)), module, BreakMangler::EDIT_STEP_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(48,ey)), module, BreakMangler::EDIT_STEP_SLICE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(58,ey)), module, BreakMangler::EDIT_STEP_PITCH_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(68,ey)), module, BreakMangler::EDIT_STEP_VOLUME_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(78,ey)), module, BreakMangler::EDIT_STEP_REVERSE_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(88,ey)), module, BreakMangler::EDIT_STEP_REPEAT_PARAM));
		addParam(createParamCentered<RoundBlackKnob>(mm2px(Vec(98,ey)), module, BreakMangler::EDIT_STEP_PROB_PARAM));
		addParam(createParamCentered<CKSS>(mm2px(Vec(108,ey)), module, BreakMangler::EDIT_STEP_MUTE_PARAM));
		addParam(createParamCentered<VCVButton>(mm2px(Vec(118,ey)), module, BreakMangler::APPLY_STEP_PARAM));

		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(248,ey)), module, BreakMangler::MIX_LEFT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(256,ey)), module, BreakMangler::MIX_RIGHT_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(mm2px(Vec(266,ey)), module, BreakMangler::GATE_OUT_OUTPUT));
	}

		void onSelectKey(const SelectKeyEvent& e) override {
		if (warriorIsModuleMenuKey(e.key, e.mods, e.action)) {
			createContextMenu();
			e.consume(this);
			return;
		}
		ModuleWidget::onSelectKey(e);
	}
	void onHoverKey(const HoverKeyEvent& e) override {
		if (warriorIsModuleMenuKey(e.key, e.mods, e.action)) {
			createContextMenu();
			e.consume(this);
			return;
		}
		ModuleWidget::onHoverKey(e);
	}

void appendContextMenu(Menu* menu) override {
	try {
		BreakMangler* module = dynamic_cast<BreakMangler*>(this->module);
		if (!module) return;
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Samples (per slot)"));
		for (int i=0;i<BreakMangler::NUM_SLOTS;i++) {
			int slot=i;
			std::string name = "Empty";
			{
				std::lock_guard<std::mutex> lock(module->stateMutex);
				name = module->slots[slot].sampleName.empty() ? "Empty" : module->slots[slot].sampleName;
			}
			menu->addChild(createMenuLabel(string::f("Slot %02d: %s", i+1, name.c_str())));
			menu->addChild(createMenuItem(string::f("Slot %02d: Load sample...", i+1), "", [=]() {
				osdialog_filters* filters = osdialog_filters_parse("WAV:wav;AIFF:aif,aiff;FLAC:flac;MP3:mp3;OGG:ogg");
				char* pathC = osdialog_file(OSDIALOG_OPEN, NULL, NULL, filters);
				osdialog_filters_free(filters);
				if (!pathC) return; std::string path=pathC; std::free(pathC); module->loadSampleToSlot(slot,path);
			}));
			menu->addChild(createMenuItem(string::f("Slot %02d: Paste file path from clipboard", i+1), "", [=]() {
				std::string path = getClipboardFilePath(); if (!path.empty()) module->loadSampleToSlot(slot,path);
			}));
			menu->addChild(createMenuItem(string::f("Slot %02d: Clear sample", i+1), "", [=]() {
				std::lock_guard<std::mutex> lock(module->stateMutex);
				module->slots[slot].buffer.reset(); module->slots[slot].recBuffer.clear(); module->slots[slot].sampleName="Empty"; module->slots[slot].samplePath.clear(); module->slots[slot].sampleRelativePath.clear(); module->slots[slot].playing=false;
			}));
		}
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Pattern editor (uses Edit Slot/Bank/Pattern/Step params)"));
		menu->addChild(createMenuItem("Apply step edit to selected slot/bank/pattern/step", "", [=]() { module->applyStepEdit(); }));
		menu->addChild(createMenuItem("Copy selected step", "", [=]() { module->copyStep(); }));
		menu->addChild(createMenuItem("Paste step to selected step", "", [=]() { module->pasteStep(); }));
		menu->addChild(createMenuItem("Clear selected step", "", [=]() { module->clearStep(); }));
		menu->addChild(createMenuItem("Copy selected pattern", "", [=]() { module->copyPattern(); }));
		menu->addChild(createMenuItem("Paste pattern to selected slot/bank/pattern", "", [=]() { module->pastePattern(); }));
		menu->addChild(createMenuItem("Clear selected pattern", "", [=]() { module->clearPattern(); }));
		menu->addChild(createMenuItem("Randomize selected pattern", "", [=]() { module->randomizePattern(); }));
		menu->addChild(createMenuItem("Set selected slot pattern length to Edit Step value", "", [=]() { module->setPatternLengthFromEditStep(); }));
		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Slicing"));
		menu->addChild(createMenuItem("Reset selected slot slices to equal", "", [=]() { module->resetSelectedSlotSlicesToEqual(); }));
		menu->addChild(createMenuItem("Detect transients for selected slot", "", [=]() { module->detectTransientsSelectedSlot(); }));
		} catch (...) {
		// Never throw into Rack menu building (RackAccess catches exceptions).
	}
}
};

Model* modelBreakMangler = createModel<BreakMangler, BreakManglerWidget>("BreakMangler");
