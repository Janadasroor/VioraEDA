// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Janada Sroor

#include "waveform_expression_parser.h"
#include "waveform_math_processor.h"
#include <QRegularExpression>
#include <QDebug>
#include <limits>
#include <cmath>

bool WaveformExpressionParser::parseExpression(const QString &expression, const QStringList &availableSignalKeys, QStringList &signalNames, QString &error) {
    QRegularExpression vRe("V\\(([^)]+)\\)", QRegularExpression::CaseInsensitiveOption);
    QRegularExpression iRe("I\\(([^)]+)\\)", QRegularExpression::CaseInsensitiveOption);
    QRegularExpression pRe("P\\(([^)]+)\\)", QRegularExpression::CaseInsensitiveOption);
    
    QMap<QString, QStringList> exprPatterns;
    exprPatterns["V"] = QStringList();
    exprPatterns["I"] = QStringList();
    exprPatterns["P"] = QStringList();
    
    auto extractSignal = [&signalNames, &availableSignalKeys](const QString &type, const QString &net) -> bool {
        QString prefix = QString("%1(%2)").arg(type).arg(net);
        for (const QString &key : availableSignalKeys) {
            if (key.toLower() == prefix.toLower() || key.toLower() == net.toLower()) {
                QString storedNetName;
                QRegularExpression extractRe(QString("^%1\\((.+)\\)$").arg(type), QRegularExpression::CaseInsensitiveOption);
                QRegularExpressionMatch m = extractRe.match(key);
                if (m.hasMatch()) {
                    storedNetName = m.captured(1);
                } else {
                    storedNetName = key;
                }
                if (!signalNames.contains(storedNetName)) {
                    signalNames.append(storedNetName);
                    qDebug() << "parseExpression: added" << storedNetName << "to signalNames";
                }
                return true;
            }
        }
        return false;
    };
    
    QRegularExpressionMatchIterator itV = vRe.globalMatch(expression);
    while (itV.hasNext()) {
        QRegularExpressionMatch match = itV.next();
        QString net = match.captured(1);
        qDebug() << "parseExpression: found V(" << net << ")";
        if (!extractSignal("V", net)) {
            error = QString("Signal 'V(%1)' not found").arg(net);
            return false;
        }
    }
    
    QRegularExpressionMatchIterator itI = iRe.globalMatch(expression);
    while (itI.hasNext()) {
        QRegularExpressionMatch match = itI.next();
        QString net = match.captured(1);
        qDebug() << "parseExpression: found I(" << net << ")";
        if (!extractSignal("I", net)) {
            error = QString("Signal 'I(%1)' not found").arg(net);
            return false;
        }
    }
    
    QRegularExpressionMatchIterator itP = pRe.globalMatch(expression);
    while (itP.hasNext()) {
        QRegularExpressionMatch match = itP.next();
        QString net = match.captured(1);
        qDebug() << "parseExpression: found P(" << net << ")";
        if (!extractSignal("P", net)) {
            error = QString("Signal 'P(%1)' not found").arg(net);
            return false;
        }
    }
    
    QRegularExpression funcRe("(derivative|integral)\\(([VI])\\(([^)]+)\\)\\)", QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator itFunc = funcRe.globalMatch(expression);
    while (itFunc.hasNext()) {
        QRegularExpressionMatch match = itFunc.next();
        QString func = match.captured(1).toLower();
        QString type = match.captured(2).toUpper();
        QString net = match.captured(3);
        qDebug() << "parseExpression: found" << func << "(" << type << "(" << net << "))";
        if (!extractSignal(type, net)) {
            error = QString("Signal '%1(%2)' not found").arg(type).arg(net);
            return false;
        }
    }
    
    qDebug() << "Parsed expression:" << expression << "found signals:" << signalNames;
    return true;
}

bool WaveformExpressionParser::evaluateExpression(const QString &expression, const QStringList &signalNames, const QMap<QString, SignalData> &allSignals, QVector<double> &time, QVector<double> &values) {
    qDebug() << "evaluateExpression: expression=" << expression << "signalNames=" << signalNames;
    if (signalNames.isEmpty()) {
        qDebug() << "evaluateExpression: no signal names provided, returning false";
        return false;
    }
    
    QMap<QString, QPair<QVector<double>, QVector<double>>> signalData;
    for (const QString &sig : signalNames) {
        QStringList prefixes = {sig, QString("V(%1)").arg(sig), QString("I(%1)").arg(sig), QString("P(%1)").arg(sig)};
        QString foundKey;
        for (const QString &key : prefixes) {
            if (allSignals.contains(key)) {
                foundKey = key;
                break;
            }
        }
        if (foundKey.isEmpty()) {
            qDebug() << "evaluateExpression: signal" << sig << "not found with any prefix";
            return false;
        }
        signalData[sig] = qMakePair(allSignals[foundKey].time, allSignals[foundKey].values);
        qDebug() << "evaluateExpression: found key" << foundKey << "with" << allSignals[foundKey].values.size() << "values";
    }
    
    int minSize = std::numeric_limits<int>::max();
    for (const QString &sig : signalNames) {
        if (!signalData.contains(sig)) {
            qDebug() << "evaluateExpression: signalData missing key" << sig;
            return false;
        }
        minSize = qMin(minSize, signalData[sig].first.size());
        minSize = qMin(minSize, signalData[sig].second.size());
    }
    
    if (minSize == 0 || minSize == std::numeric_limits<int>::max()) {
        qDebug() << "evaluateExpression: invalid minSize" << minSize;
        return false;
    }
    
    time = signalData[signalNames[0]].first.mid(0, minSize);
    values.resize(minSize);
    
    QHash<QString, int> funcKeyToIndex;
    QVector<QVector<double>> funcVectors;
    QString expr = expression;
    
    QRegularExpression funcRe("(derivative|integral)\\(([VI])\\(([^)]+)\\)\\)", QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator itFunc = funcRe.globalMatch(expr);
    QVector<QPair<QString, QString>> funcPlaceholders;
    int funcIdx = 1000;
    while (itFunc.hasNext()) {
        QRegularExpressionMatch match = itFunc.next();
        QString func = match.captured(1).toLower();
        QString type = match.captured(2);
        QString net = match.captured(3);
        QString funcKey = match.captured(0);
        
        if (funcKeyToIndex.contains(funcKey)) continue;
        
        QStringList prefixes = {net, QString("%1(%2)").arg(type).arg(net)};
        QString sigKey;
        for (const QString &k : prefixes) {
            if (signalData.contains(k)) {
                sigKey = k;
                break;
            }
        }
        if (!sigKey.isEmpty()) {
            QVector<double> result;
            if (func == "derivative") {
                result = WaveformMathProcessor::computeDerivative(signalData[sigKey].first, signalData[sigKey].second);
            } else if (func == "integral") {
                result = WaveformMathProcessor::computeIntegral(signalData[sigKey].first, signalData[sigKey].second);
            }
            if (!result.isEmpty()) {
                funcKeyToIndex[funcKey] = funcVectors.size();
                funcVectors.append(std::move(result));
                QString placeholder = QString("f%1").arg(funcIdx++);
                funcPlaceholders.append({funcKey, placeholder});
            }
        }
    }
    
    for (const auto &p : funcPlaceholders) {
        expr.replace(p.first, p.second);
    }
    
    for (int i = 0; i < signalNames.size(); ++i) {
        QStringList patterns = {
            QString("V\\(%1\\)").arg(QRegularExpression::escape(signalNames[i])),
            QString("I\\(%1\\)").arg(QRegularExpression::escape(signalNames[i])),
            QString("P\\(%1\\)").arg(QRegularExpression::escape(signalNames[i]))
        };
        for (const QString &pattern : patterns) {
            QRegularExpression re(pattern, QRegularExpression::CaseInsensitiveOption);
            expr.replace(re, QString("s%1").arg(i));
        }
    }
    
    qDebug() << "evaluateExpression: transformed expr=" << expr;
    qDebug() << "evaluateExpression: minSize=" << minSize << "time.size=" << time.size();
    
    QVector<QVector<double>> signalVectors;
    signalVectors.reserve(signalNames.size());
    for (int idx = 0; idx < signalNames.size(); ++idx) {
        const QString &sig = signalNames[idx];
        if (!signalData.contains(sig)) {
            qDebug() << "evaluateExpression: ERROR - signalData missing during vector creation";
            return false;
        }
        signalVectors.append(signalData[sig].second.mid(0, minSize));
        if (signalVectors.last().size() != minSize) {
            qDebug() << "evaluateExpression: WARNING - vector size mismatch";
        }
        qDebug() << "evaluateExpression: signal" << idx << "(" << sig << ") size=" << signalVectors.last().size() 
                 << "first 3 values:" << (signalVectors.last().size() > 0 ? signalVectors.last()[0] : 0) 
                 << (signalVectors.last().size() > 1 ? signalVectors.last()[1] : 0)
                 << (signalVectors.last().size() > 2 ? signalVectors.last()[2] : 0);
    }
    
    // Pre-tokenize and compile expression once outside the sample loop
    struct CompiledToken {
        enum Kind { Constant, Signal, Func };
        Kind kind = Constant;
        double constant = 0.0;
        int index = -1;
    };

    QStringList tokens;
    QList<QChar> operators;
    QString current;
    bool expectOperand = true;
    const QString eval = expr.trimmed();
    for (int pos = 0; pos < eval.length(); ++pos) {
        const QChar c = eval[pos];
        if (c.isSpace()) continue;
        const bool isSign = (c == '+' || c == '-');
        const bool isExpSign = isSign && !current.isEmpty() &&
                               (current.endsWith('e', Qt::CaseInsensitive)) &&
                               (current.length() >= 2 && (current[current.length() - 2].isDigit() || current[current.length() - 2] == '.'));
        if (isSign && (expectOperand || isExpSign)) {
            current += c;
            expectOperand = false;
        } else if (c == '+' || c == '-' || c == '*' || c == '/') {
            if (!current.isEmpty()) {
                tokens.append(current.trimmed());
                current.clear();
            }
            operators.append(c);
            expectOperand = true;
        } else {
            current += c;
            expectOperand = false;
        }
    }
    if (!current.isEmpty()) {
        tokens.append(current.trimmed());
    }

    if (tokens.isEmpty() || operators.size() >= tokens.size()) {
        qDebug() << "evaluateExpression: ERROR - invalid token/operator structure for eval=" << eval;
        values.fill(0.0);
        return false;
    }

    static const QRegularExpression sigRe("^s(\\d+)$");
    static const QRegularExpression funcTokenRe("^f(\\d+)$");
    QVector<CompiledToken> compiled;
    compiled.reserve(tokens.size());
    for (const QString& rawTok : tokens) {
        CompiledToken ct;
        QString tok = rawTok;
        double sign = 1.0;
        if (tok.startsWith('-')) { sign = -1.0; tok = tok.mid(1); }
        else if (tok.startsWith('+')) { tok = tok.mid(1); }

        bool ok = false;
        double val = rawTok.toDouble(&ok);
        if (ok) {
            ct.kind = CompiledToken::Constant;
            ct.constant = val;
        } else {
            QRegularExpressionMatch match = sigRe.match(tok);
            if (match.hasMatch()) {
                ct.kind = CompiledToken::Signal;
                ct.index = match.captured(1).toInt();
                ct.constant = sign;
            } else {
                match = funcTokenRe.match(tok);
                if (match.hasMatch()) {
                    ct.kind = CompiledToken::Func;
                    ct.index = match.captured(1).toInt() - 1000;
                    ct.constant = sign;
                } else {
                    ct.kind = CompiledToken::Constant;
                    ct.constant = 0.0;
                }
            }
        }
        compiled.append(ct);
    }

    auto resolveCompiled = [&](const CompiledToken& ct, int sampleIdx) -> double {
        switch (ct.kind) {
        case CompiledToken::Constant:
            return ct.constant;
        case CompiledToken::Signal:
            if (ct.index >= 0 && ct.index < signalVectors.size() && sampleIdx < signalVectors[ct.index].size()) {
                return ct.constant * signalVectors[ct.index][sampleIdx];
            }
            return 0.0;
        case CompiledToken::Func:
            if (ct.index >= 0 && ct.index < funcVectors.size() && !funcVectors[ct.index].isEmpty()) {
                return ct.constant * funcVectors[ct.index][qMin(sampleIdx, funcVectors[ct.index].size() - 1)];
            }
            return 0.0;
        }
        return 0.0;
    };

    for (int i = 0; i < minSize; ++i) {
        // First pass: handle * and /
        QList<double> numbers;
        QList<QChar> remainingOps;
        numbers.append(resolveCompiled(compiled[0], i));
        
        for (int k = 0; k < operators.size(); ++k) {
            QChar op = operators[k];
            double nextNum = (k + 1 < compiled.size()) ? resolveCompiled(compiled[k + 1], i) : 0.0;
            
            if (op == '*') {
                double prev = numbers.last();
                numbers.removeLast();
                numbers.append(prev * nextNum);
            } else if (op == '/') {
                if (std::abs(nextNum) <= 1e-30) {
                    if (!numbers.isEmpty()) numbers.removeLast();
                    numbers.append(0.0);
                } else {
                    double prev = numbers.last();
                    numbers.removeLast();
                    numbers.append(prev / nextNum);
                }
            } else {
                numbers.append(nextNum);
                remainingOps.append(op);
            }
        }
        
        // Second pass: handle + and -
        double result = numbers.isEmpty() ? 0.0 : numbers[0];
        for (int k = 0; k < remainingOps.size(); ++k) {
            if (k + 1 < numbers.size()) {
                if (remainingOps[k] == '+') {
                    result += numbers[k+1];
                } else if (remainingOps[k] == '-') {
                    result -= numbers[k+1];
                }
            }
        }
        
        if (!std::isfinite(result)) {
            result = 0.0;
        }
        
        if (i < 3) {
            qDebug() << "evaluateExpression: i=" << i << "eval=" << eval << "result=" << result;
        }
        values[i] = result;
    }
    
    return true;
}

double WaveformExpressionParser::evaluateSimpleMath(const QString &expr, bool &ok) {
    qDebug() << "evaluateSimpleMath called with:" << expr;
    ok = true;
    QString e = expr.trimmed();
    
    if (e.isEmpty()) {
        ok = false;
        qDebug() << "evaluateSimpleMath: empty expression";
        return 0;
    }
    
    // First, look for + or - (lowest precedence), rightmost for left-to-right associativity
    int pos = -1;
    QChar op;
    for (int i = e.length() - 1; i >= 1; --i) {
        if (e[i] == '+' || e[i] == '-') {
            // Skip scientific notation exponent signs (e.g. 1e-3, 2.5E+6)
            if ((e[i - 1] == 'e' || e[i - 1] == 'E') && i >= 2 && (e[i - 2].isDigit() || e[i - 2] == '.')) {
                continue;
            }
            // Skip unary sign immediately after another operator
            int prev = i - 1;
            while (prev >= 0 && e[prev].isSpace()) --prev;
            if (prev < 0 || e[prev] == '+' || e[prev] == '-' || e[prev] == '*' || e[prev] == '/') {
                continue;
            }
            pos = i;
            op = e[i];
            break;
        }
    }
    
    if (pos != -1) {
        QString left = e.left(pos).trimmed();
        QString right = e.mid(pos + 1).trimmed();
        
        bool leftOk, rightOk;
        double leftVal = evaluateSimpleMath(left, leftOk);
        double rightVal = evaluateSimpleMath(right, rightOk);
        
        if (!leftOk || !rightOk) {
            ok = false;
            qDebug() << "evaluateSimpleMath: failed to evaluate left or right side of" << op;
            return 0;
        }
        
        if (op == '+') {
            double result = leftVal + rightVal;
            qDebug() << "evaluateSimpleMath: " << leftVal << " + " << rightVal << " = " << result;
            return result;
        } else { // '-'
            double result = leftVal - rightVal;
            qDebug() << "evaluateSimpleMath: " << leftVal << " - " << rightVal << " = " << result;
            return result;
        }
    }
    
    // No + or - found, look for * or / (higher precedence), rightmost for left-to-right associativity
    for (int i = e.length() - 1; i >= 1; --i) {
        if (e[i] == '*' || e[i] == '/') {
            pos = i;
            op = e[i];
            break;
        }
    }
    
    if (pos != -1) {
        QString left = e.left(pos).trimmed();
        QString right = e.mid(pos + 1).trimmed();
        
        bool leftOk, rightOk;
        double leftVal = evaluateSimpleMath(left, leftOk);
        double rightVal = evaluateSimpleMath(right, rightOk);
        
        if (!leftOk || !rightOk) {
            ok = false;
            qDebug() << "evaluateSimpleMath: failed to evaluate left or right side of" << op;
            return 0;
        }
        
        if (op == '*') {
            double result = leftVal * rightVal;
            qDebug() << "evaluateSimpleMath: " << leftVal << " * " << rightVal << " = " << result;
            return result;
        } else { // '/'
            double denominator = rightVal;
            if (qFuzzyIsNull(denominator)) {
                ok = false;
                qDebug() << "evaluateSimpleMath: division by zero";
                return 0;
            }
            double result = leftVal / rightVal;
            qDebug() << "evaluateSimpleMath: " << leftVal << " / " << rightVal << " = " << result;
            return result;
        }
    }
    
    // No operators found, must be a number
    bool conversionOk;
    double val = e.toDouble(&conversionOk);
    if (!conversionOk) {
        ok = false;
        qDebug() << "evaluateSimpleMath: not a valid number:" << e;
        return 0;
    }
    qDebug() << "evaluateSimpleMath: parsed number" << val;
    return val;
}
