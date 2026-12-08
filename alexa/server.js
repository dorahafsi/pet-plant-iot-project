// Smart Plant Pet - Alexa skill endpoint
// Chain: Alexa -> HTTPS request to this server -> MQTT broker -> ESP32
// The ESP32 sleeps most of the time, so we never talk to it directly:
//  - status  : read the RETAINED message the ESP32 published at its last wake
//  - setting : publish a RETAINED config message the ESP32 reads at its next wake

const express = require('express');
const Alexa = require('ask-sdk-core');
const { ExpressAdapter } = require('ask-sdk-express-adapter');
const mqtt = require('mqtt');

const BROKER = process.env.BROKER || 'mqtt://broker.hivemq.com:1883';
const BASE = process.env.BASE_TOPIC || 'insat/plantpet/663b015c'; // "Topic base" printed by the ESP32
const PORT = process.env.PORT || 3000;

// spoken setting -> config key used by the ESP32 (same limits as the web page)
const SETTINGS = {
  soil:        { key: 'soilMin',     min: 0,   max: 100,  say: 'Soil minimum',        unit: 'percent' },
  temperature: { key: 'tempMax',     min: -20, max: 60,   say: 'Temperature maximum', unit: 'degrees' },
  light:       { key: 'lightMin',    min: 0,   max: 100,  say: 'Light minimum',       unit: 'percent' },
  interval:    { key: 'intervalMin', min: 1,   max: 1440, say: 'Wake interval',       unit: 'minutes' },
};
const MOODS = { HAPPY: 'happy', THIRSTY: 'thirsty', HOT: 'too hot', DARK: 'in the dark' };

// ---------- MQTT helpers ----------
function readStatus(timeoutMs = 4000) {
  return new Promise((resolve) => {
    const c = mqtt.connect(BROKER);
    let finished = false;
    const done = (v) => { if (finished) return; finished = true; clearTimeout(timer); c.end(true); resolve(v); };
    const timer = setTimeout(() => done(null), timeoutMs);
    c.on('connect', () => c.subscribe(`${BASE}/status`));
    c.on('message', (_topic, msg) => {            // retained message arrives right after subscribing
      try { done(JSON.parse(msg.toString())); } catch (e) { done(null); }
    });
    c.on('error', (e) => { console.log('MQTT error (status):', e.message); done(null); });
  });
}

function publishConfig(obj, timeoutMs = 4000) {
  return new Promise((resolve) => {
    const c = mqtt.connect(BROKER);
    let finished = false;
    const done = (v) => { if (finished) return; finished = true; clearTimeout(timer); c.end(true); resolve(v); };
    const timer = setTimeout(() => done(false), timeoutMs);
    c.on('connect', () => {
      c.publish(`${BASE}/config`, JSON.stringify(obj), { retain: true, qos: 1 }, (err) => done(!err));
    });
    c.on('error', (e) => { console.log('MQTT error (config):', e.message); done(false); });
  });
}

// ---------- Alexa helpers ----------
function canonical(slot) {                         // resolved slot value (handles synonyms)
  const auth = slot && slot.resolutions && slot.resolutions.resolutionsPerAuthority;
  if (auth) {
    for (const a of auth) {
      if (a.status && a.status.code === 'ER_SUCCESS_MATCH' && a.values && a.values[0]) {
        return a.values[0].value.name.toLowerCase();
      }
    }
  }
  return slot && slot.value ? slot.value.toLowerCase() : null;
}

// ---------- Intent handlers ----------
const LaunchHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'LaunchRequest',
  handle: (h) => h.responseBuilder
    .speak('Plant pet is ready. Ask how is my plant, or say set soil to forty.')
    .reprompt('Ask how is my plant.')
    .getResponse(),
};

const StatusHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'IntentRequest'
    && Alexa.getIntentName(h.requestEnvelope) === 'PlantStatusIntent',
  async handle(h) {
    const s = await readStatus();
    if (!s) return h.responseBuilder.speak('I could not reach the plant. Please try again later.').getResponse();
    const mood = MOODS[s.mood] || String(s.mood).toLowerCase();
    const text = `Your plant is ${mood}. Soil moisture is ${s.soil} percent, `
      + `temperature is ${Math.round(s.temp)} degrees, light is ${s.light} percent. `
      + 'This is from its last report.';
    return h.responseBuilder.speak(text).getResponse();
  },
};

const SetThresholdHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'IntentRequest'
    && Alexa.getIntentName(h.requestEnvelope) === 'SetThresholdIntent',
  async handle(h) {
    const slots = h.requestEnvelope.request.intent.slots || {};
    const name = canonical(slots.setting);
    const amount = Number(slots.amount && slots.amount.value);
    const s = SETTINGS[name];
    if (!s || Number.isNaN(amount)) {
      return h.responseBuilder
        .speak('Which setting and which value? For example, set soil to forty.')
        .reprompt('For example, set soil to forty.')
        .getResponse();
    }
    if (amount < s.min || amount > s.max) {
      return h.responseBuilder.speak(`${s.say} must be between ${s.min} and ${s.max}.`).getResponse();
    }
    const ok = await publishConfig({ [s.key]: amount });
    const text = ok
      ? `Okay. ${s.say} set to ${amount} ${s.unit}. The plant applies it at its next wake up.`
      : 'I could not send the new setting. Please try again later.';
    return h.responseBuilder.speak(text).getResponse();
  },
};

const HelpHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'IntentRequest'
    && Alexa.getIntentName(h.requestEnvelope) === 'AMAZON.HelpIntent',
  handle: (h) => h.responseBuilder
    .speak('You can ask how is my plant, or change a setting, for example set temperature to thirty.')
    .reprompt('Try: how is my plant.')
    .getResponse(),
};

const StopHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'IntentRequest'
    && ['AMAZON.CancelIntent', 'AMAZON.StopIntent', 'AMAZON.NavigateHomeIntent'].includes(Alexa.getIntentName(h.requestEnvelope)),
  handle: (h) => h.responseBuilder.speak('Goodbye.').getResponse(),
};

const FallbackHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'IntentRequest'
    && Alexa.getIntentName(h.requestEnvelope) === 'AMAZON.FallbackIntent',
  handle: (h) => h.responseBuilder
    .speak('Sorry, I did not get that. Ask how is my plant, or say set soil to forty.')
    .reprompt('Ask how is my plant.')
    .getResponse(),
};

const SessionEndedHandler = {
  canHandle: (h) => Alexa.getRequestType(h.requestEnvelope) === 'SessionEndedRequest',
  handle: (h) => h.responseBuilder.getResponse(),
};

const ErrorHandler = {
  canHandle: () => true,
  handle(h, error) {
    console.log('Error:', error.message);
    return h.responseBuilder.speak('Sorry, something went wrong.').getResponse();
  },
};

// ---------- Server ----------
const skill = Alexa.SkillBuilders.custom()
  .addRequestHandlers(LaunchHandler, StatusHandler, SetThresholdHandler, HelpHandler,
                      StopHandler, FallbackHandler, SessionEndedHandler)
  .addErrorHandlers(ErrorHandler)
  .create();

// Signature + timestamp checks protect the endpoint from fake requests.
// NO_VERIFY=1 is only for local tests with hand-made JSON requests.
const verify = !process.env.NO_VERIFY;
const adapter = new ExpressAdapter(skill, verify, verify);

const app = express();
app.get('/', (_req, res) => res.send('Plant pet skill server is running'));
app.post('/', adapter.getRequestHandlers());
app.listen(PORT, () => console.log(`Skill server on port ${PORT} | broker ${BROKER} | base ${BASE} | verify ${verify}`));
