"""Merge measured menu-effect reports while retaining each assertion's source run."""
import argparse,collections,json
from pathlib import Path

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runs',nargs='+',required=True,type=Path)
    p.add_argument('--output',required=True,type=Path)
    a=p.parse_args();cases={};runs=[]
    for root in a.runs:
        root=root.resolve();report=json.loads((root/'menu-effects-review.json').read_text())
        if report['installed'] or report['physical_input']:raise ValueError('Not an isolated report')
        runs.append(str(root))
        for label,result in report['options'].items():cases[label]=dict(result,source_run=str(root))
    counts=dict(collections.Counter(v['status'] for v in cases.values()))
    result=dict(runs=runs,installed=False,physical_input=False,counts=counts,options=cases,
                scope='Standalone Windows native D3D12 gameplay and shared menu callbacks; packaged XAML focus and Xbox display synchronization unverified.')
    a.output.parent.mkdir(parents=True,exist_ok=True)
    a.output.with_suffix('.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    lines=['# Limbo: efeitos reais do menu D3D12','',result['scope'],'',
           'Testes por scripts, controle virtual e desktop privado. Nenhum pacote ou certificado instalado.',
           'As 55 opções foram avaliadas com contrastes representativos; os 301 valores não foram todos submetidos a comparações funcionais.',
           'As condições sem evento real no Limbo são explicitamente não comprovadas. Não são aprovação por alteração de configuração.','',
           '| Opção / ação | Resultado | Evidência / limite |','| --- | --- | --- |']
    clean=lambda s:str(s).replace('|','/').replace('\n',' ')
    for label,v in cases.items():lines.append('| '+' | '.join(map(clean,[label,v['status'],v['detail']]))+' |')
    lines+=['','## Evidências','']
    for root in a.runs:
        root=root.resolve()
        lines.append(f'- [Relatório detalhado e capturas: {root.name}]({(root/"menu-effects-review.json").as_posix()})')
    lines+=['','Mudanças no descritor de sampler não garantem diferença visual em texturas sem mipmaps apropriados.',
            'As notificações de compilação/pressão/limitador usam eventos diagnósticos nos produtores reais; não representam compilação ou troféu real.',
            'A escala interna requer evidência de resolution_scale_effects.py; estados de indisponibilidade não são aprovação funcional.',
            'VSync tem teste de política de apresentação; falta confirmação de sincronização física no Xbox.','']
    a.output.with_suffix('.md').write_text('\n'.join(lines),encoding='utf-8')
    print(json.dumps(counts,indent=2))
    return any(v['status'].startswith(('FAIL','ERROR')) for v in cases.values())
if __name__=='__main__':raise SystemExit(main())
