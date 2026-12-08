// Fale morskie (Gerstner) wspolne dla water.vert i water.frag.
// Wspolrzedne fal sa w swiecie modulo kOceanPeriod; wektory falowe maja calkowita liczbe okresow na kOceanPeriod,
// wiec przejscie przez granice okresu nie daje skoku. Faza liczona czesciowo na liczbach calkowitych
// (precyzja dla krotkich fal daleko od 0).
#ifndef KAPUT_OCEAN_GLSL
#define KAPUT_OCEAN_GLSL

const float kOceanPeriod = 4096.0;
const int kOceanWaves = 32;

struct OceanWave {
    vec2 dir;     // jednostkowy kierunek
    ivec2 mn;     // wektor falowy w okresach na kOceanPeriod
    float k;      // liczba falowa 2pi/lambda
    float lambda; // dlugosc fali (m)
    float amp;    // amplituda (m)
    float chop;   // Q*A*k - ostrosc grzbietow
    float omega;  // czestosc katowa (dyspersja glebokiej wody)
};

// seaState 0 = gladkie morze, 1 = sztorm. wind = kat wiatru (rad).
OceanWave oceanWave(int i, float seaState, float wind) {
    float s = clamp(seaState, 0.0, 1.0);
    float lambdaMax = mix(6.0, 110.0, s * s * 0.6 + s * 0.4);
    float ratio = pow(0.14 / lambdaMax, 1.0 / float(kOceanWaves - 1));
    float fi = float(i);
    float lambda = lambdaMax * pow(ratio, fi);
    // Kierunki: dlugie fale wzdluz wiatru, krotkie bardziej rozrzucone.
    float spread = mix(0.45, 1.35, fi / float(kOceanWaves - 1));
    float a = wind + (fract(fi * 0.6180339 + 0.13) * 2.0 - 1.0) * spread;
    vec2 want = vec2(cos(a), sin(a)) * (kOceanPeriod / lambda);
    OceanWave w;
    w.mn = ivec2(round(want));
    if (w.mn == ivec2(0)) w.mn = ivec2(1, 0);
    vec2 kv = vec2(w.mn) * (6.2831853 / kOceanPeriod);
    w.k = length(kv);
    w.dir = kv / w.k;
    w.lambda = 6.2831853 / w.k;
    float steep = mix(0.035, 0.12, s) * mix(1.0, 0.45, fi / float(kOceanWaves - 1));
    w.amp = steep / w.k;
    // Suma Q*A*k po falach ~ mix(0.35, 0.95) - ostre grzbiety bez petli.
    float chopTotal = mix(0.35, 0.95, s);
    w.chop = steep * chopTotal / (mix(0.035, 0.12, s) * 0.73 * float(kOceanWaves));
    w.omega = sqrt(9.81 * w.k);
    return w;
}

// Faza fali (rad) w punkcie p (swiat modulo okres, moze wyjsc poza 0..okres) w chwili t.
float oceanPhase(OceanWave w, vec2 p, float t, int i) {
    vec2 hi = floor(p / 64.0);
    vec2 lo = p - hi * 64.0;
    ivec2 h = ivec2(hi);
    int c = (w.mn.x * h.x + w.mn.y * h.y) & 63; // m*64*h/4096 = m*h/64 okresow: czesc calkowita modulo 1
    float cycles = float(c) / 64.0 + dot(vec2(w.mn), lo) / kOceanPeriod;
    cycles += -w.omega * t / 6.2831853 + fract(float(i) * 0.7548777);
    return fract(cycles) * 6.2831853;
}

#endif
